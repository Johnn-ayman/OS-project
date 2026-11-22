#include "kheap.h"

#include <inc/memlayout.h>
#include <inc/dynamic_allocator.h>
#include <kern/conc/sleeplock.h>
#include <kern/proc/user_environment.h>
#include <kern/mem/memory_manager.h>
#include "../conc/kspinlock.h"
#include "../conc/ksemaphore.h"
#include <kern/cpu/cpu.h>

/************************************************************************************/
//==================================================================================//
//============================== GIVEN FUNCTIONS ===================================//
//==================================================================================//
//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [0] GIVEN FUNCTIONS
//==============================================
// [1] INITIALIZE KERNEL HEAP:
//==============================================
void kheap_init()
{
	//==================================================================================
	//DON'T CHANGE THESE LINES==========================================================
	//==================================================================================
	{
		buddy_init();
		set_kheap_strategy(KHP_PLACE_CUSTOMFIT);
		kheapPageAllocStart = KERNEL_HEAP_START;
		kheapPageAllocBreak = KERNEL_HEAP_START;
	}
	//==================================================================================
	//==================================================================================
}
/************************************************************************************/

//==================================================================================//
//============================ REQUIRED FUNCTIONS ==================================//
//==================================================================================//
/**************************************************/
/* LOCAL DATA & HELPERS (used by the functions below) */
/**************************************************/
//Marker of a page that belongs to the Buddy System (block allocator).
//It is a software-available bit of the page table entry: 0x800 is the only bit of PERM_AVAILABLE
//that is used neither by PERM_BUFFERED (0x200) nor by PERM_UHPAGE (0x400).
//map_frame()/unmap_frame() keep the available bits, so the marker survives un-mapping and
//MUST be cleared explicitly (see delete_buddy_space).
#define PERM_BUDDY_PAGE 0x800

//Max number of physical frames handled by the reverse map (2 GB, the max RAM supported by Bochs)
#define KHEAP_MAX_FRAMES (0x80000000 / PAGE_SIZE)

//A free area (hole) of the page allocator. The node of an area is kheapAreaNodes[index of its first page]
struct KHeapFreeArea
{
	uint32 numPages;
	LIST_ENTRY(KHeapFreeArea) prev_next_info;
};
LIST_HEAD(KHeapFreeAreaList, KHeapFreeArea);

//ONE lock protects ALL the shared data of the kernel heap: the buddy lists (freeBlockLists, used by
//the dynamic allocator, which has no lock of its own), the page allocator data below, the break
//and the reverse map. Zero-initialized => unlocked.
//Lock order: ProcessQueues.qlock -> kheapLock -> MemFrameLists.mfllock
static struct kspinlock kheapLock;
//Free areas of the page allocator (all of them lie below the break), sorted by address
static struct KHeapFreeAreaList kheapFreeAreas;
static struct KHeapFreeArea kheapAreaNodes[NUM_OF_KHEAP_PAGES];
//Number of pages of the allocated area that starts at each heap page (0 if no area starts there)
static uint32 kheapAllocPages[NUM_OF_KHEAP_PAGES];
//Reverse map: physical frame number -> virtual address (page base) of the kernel heap page mapped on it (0 if none)
static uint32 kheapFrameToVA[KHEAP_MAX_FRAMES];

//Add the given pages (by index in the heap) to the free areas: merge with the adjacent free areas and
//move the break down if the resulting area touches it. Lock must be held.
static void kheap_add_free_area(uint32 startIdx, uint32 numPages)
{
	struct KHeapFreeArea *prev = NULL;
	struct KHeapFreeArea *next = LIST_FIRST(&kheapFreeAreas);
	//Find the free areas just before/after the given one
	while (next != NULL && (uint32)(next - kheapAreaNodes) < startIdx)
	{
		prev = next;
		next = LIST_NEXT(next);
	}

	uint32 start = startIdx;
	uint32 count = numPages;
	struct KHeapFreeArea *after = prev;		//the area after which the result will be inserted
	if (prev != NULL && (uint32)(prev - kheapAreaNodes) + prev->numPages == start)
	{
		//merge with the previous free area
		start = (uint32)(prev - kheapAreaNodes);
		count += prev->numPages;
		after = LIST_PREV(prev);
		LIST_REMOVE(&kheapFreeAreas, prev);
	}
	if (next != NULL && start + count == (uint32)(next - kheapAreaNodes))
	{
		//merge with the next free area
		count += next->numPages;
		LIST_REMOVE(&kheapFreeAreas, next);
	}

	if (KERNEL_HEAP_START + (start + count) * PAGE_SIZE == kheapPageAllocBreak)
	{
		//the area is the last one: move the break down instead of keeping a free area
		kheapPageAllocBreak = KERNEL_HEAP_START + start * PAGE_SIZE;
		return;
	}

	struct KHeapFreeArea *area = &kheapAreaNodes[start];
	area->numPages = count;
	if (after == NULL)
	{
		LIST_INSERT_HEAD(&kheapFreeAreas, area);
	}
	else
	{
		LIST_INSERT_AFTER(&kheapFreeAreas, after, area);
	}
}

//Find space for the given number of pages using CUSTOM FIT (exact fit, else worst fit, else extend the break),
//then allocate & map its frames (supervisor only, writeable).
//Return NULL (without changing anything) if the heap has no enough space.
//NOTE: if there is no free physical frame, allocate_frame() panics (it never returns an error).
//Lock must be held.
static void *kheap_alloc_pages(uint32 numPages)
{
	struct KHeapFreeArea *area;
	struct KHeapFreeArea *chosen = NULL;
	struct KHeapFreeArea *worst = NULL;
	uint32 startIdx;

	//1. Search the free areas: EXACT fit, otherwise WORST fit
	for (area = LIST_FIRST(&kheapFreeAreas); area != NULL; area = LIST_NEXT(area))
	{
		if (area->numPages == numPages)
		{
			chosen = area;
			break;
		}
		if (area->numPages > numPages && (worst == NULL || area->numPages > worst->numPages))
		{
			worst = area;
		}
	}
	if (chosen == NULL)
		chosen = worst;

	if (chosen != NULL)
	{
		//take the pages from the beginning of the chosen area, the remaining pages stay a free area
		startIdx = (uint32)(chosen - kheapAreaNodes);
		uint32 remaining = chosen->numPages - numPages;
		struct KHeapFreeArea *prev = LIST_PREV(chosen);
		LIST_REMOVE(&kheapFreeAreas, chosen);
		if (remaining > 0)
		{
			struct KHeapFreeArea *rest = &kheapAreaNodes[startIdx + numPages];
			rest->numPages = remaining;
			if (prev == NULL)
			{
				LIST_INSERT_HEAD(&kheapFreeAreas, rest);
			}
			else
			{
				LIST_INSERT_AFTER(&kheapFreeAreas, prev, rest);
			}
		}
	}
	else
	{
		//no suitable free area: extend the break if there is enough unused space
		uint32 availPages = (KERNEL_HEAP_MAX - kheapPageAllocBreak) / PAGE_SIZE;
		if (numPages > availPages)
			return NULL;
		startIdx = (kheapPageAllocBreak - KERNEL_HEAP_START) / PAGE_SIZE;
		kheapPageAllocBreak += numPages * PAGE_SIZE;
	}

	//2. Allocate & map the frames
	for (uint32 p = 0; p < numPages; ++p)
	{
		uint32 va = KERNEL_HEAP_START + (startIdx + p) * PAGE_SIZE;
		struct FrameInfo *ptr_fi = NULL;
		allocate_frame(&ptr_fi);
		map_frame(ptr_page_directory, ptr_fi, va, PERM_WRITEABLE);

		uint32 frameNum = to_frame_number(ptr_fi);
		if (frameNum >= KHEAP_MAX_FRAMES)
			panic("kheap: physical frame #%d is beyond the capacity of the reverse map (%d frames)", frameNum, KHEAP_MAX_FRAMES);
		kheapFrameToVA[frameNum] = va;
	}
	kheapAllocPages[startIdx] = numPages;
	return (void *)(KERNEL_HEAP_START + startIdx * PAGE_SIZE);
}

//Un-map & free the frames of the given pages (by index in the heap), clearing their reverse map entries
//BEFORE the frames are released. The page tables are NOT removed. Lock must be held.
static void kheap_unmap_pages(uint32 startIdx, uint32 numPages)
{
	for (uint32 p = 0; p < numPages; ++p)
	{
		uint32 va = KERNEL_HEAP_START + (startIdx + p) * PAGE_SIZE;
		uint32 *ptr_table = NULL;
		struct FrameInfo *ptr_fi = get_frame_info(ptr_page_directory, va, &ptr_table);
		if (ptr_fi != NULL)
		{
			uint32 frameNum = to_frame_number(ptr_fi);
			//clear only the entry that belongs to this page
			if (frameNum < KHEAP_MAX_FRAMES && kheapFrameToVA[frameNum] == va)
				kheapFrameToVA[frameNum] = 0;
			unmap_frame(ptr_page_directory, va);
			//unmap_frame() flushes the TLB entry only if the kernel directory is the current one, but a kernel heap
			//page is shared by ALL address spaces: flush it on this CPU so that a later re-mapping never sees a stale entry
			invlpg((void *)va);
		}
	}
	kheapAllocPages[startIdx] = 0;
}

/**************************************************/
/* BLOCK ALLOCATOR */
/**************************************************/
void* create_buddy_space()
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [4] create_buddy_space
	//Your code is here
	//Comment the following line
	//panic("create_buddy_space() not implemented");

	//Called by the dynamic allocator while kmalloc() holds the heap lock => don't acquire it again
	bool lock_already_held = holding_kspinlock(&kheapLock);
	if (!lock_already_held)
	{
		acquire_kspinlock(&kheapLock);
	}

	//a buddy page is a single page of the page allocator, marked as a Buddy System page
	void *va = kheap_alloc_pages(1);
	if (va != NULL)
	{
		pt_set_page_permissions(ptr_page_directory, (uint32)va, PERM_BUDDY_PAGE, 0);
	}

	if (!lock_already_held)
	{
		release_kspinlock(&kheapLock);
	}
	return va;
}

void  delete_buddy_space(void *va)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [5] delete_buddy_space
	//Your code is here
	//Comment the following line
	//panic("delete_buddy_space() not implemented");

	//Called by the dynamic allocator while kfree() holds the heap lock => don't acquire it again
	bool lock_already_held = holding_kspinlock(&kheapLock);
	if (!lock_already_held)
	{
		acquire_kspinlock(&kheapLock);
	}

	uint32 addr = (uint32)va;
	bool isInvalid = 1;
	if (addr >= kheapPageAllocStart && addr < kheapPageAllocBreak && (addr & (PAGE_SIZE - 1)) == 0)
	{
		int perm = pt_get_page_permissions(ptr_page_directory, addr);
		if (perm != -1 && (perm & PERM_BUDDY_PAGE) && kheapAllocPages[(addr - KERNEL_HEAP_START) / PAGE_SIZE] == 1)
			isInvalid = 0;
	}
	if (!isInvalid)
	{
		uint32 idx = (addr - KERNEL_HEAP_START) / PAGE_SIZE;
		kheap_unmap_pages(idx, 1);
		//the marker survives the un-mapping: clear it explicitly (other bits are kept)
		pt_set_page_permissions(ptr_page_directory, addr, 0, PERM_BUDDY_PAGE);
		kheap_add_free_area(idx, 1);
	}

	if (!lock_already_held)
	{
		release_kspinlock(&kheapLock);
	}
	if (isInvalid)
		panic("delete_buddy_space: invalid buddy page address %x", addr);
}

/**************************************************/
/* PAGE ALLOCATOR */
/**************************************************/
void* kmalloc(unsigned int size)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [6] kmalloc
	//Your code is here
	//Comment the following line
	//kpanic_into_prompt("kmalloc() is not implemented yet...!!");

	/*EFFICIENT IMPLEMENTATION ~O(#FREE BLOCKS + #ALLOCATED PAGES) IS REQUIRED */

	//Routing between the two allocators:
	//The slides send sizes "<= DYN_ALLOC_MAX_BLOCK_SIZE" to the block allocator, but the largest block
	//(DYN_ALLOC_MAX_BLOCK_SIZE) also holds its META_DATA_SIZE bytes of metadata, so the dynamic allocator
	//can serve at most (DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE) bytes. Practical resolution (the slides do
	//NOT state this exact condition): use the block allocator only when size + META_DATA_SIZE fits in the
	//largest block, written as below to avoid the overflow of size + META_DATA_SIZE. Larger sizes go to the page allocator.
	void *va = NULL;

	//Protect the shared heap data (buddy lists, free areas, break, reverse map)
	acquire_kspinlock(&kheapLock);
	{
		if (size <= DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE)
		{
			//[BLOCK ALLOCATOR] (may call create_buddy_space() while the lock is held)
			va = alloc_block(size);
		}
		else if (size <= KERNEL_HEAP_MAX - KERNEL_HEAP_START)	//also avoids the overflow of ROUNDUP
		{
			//[PAGE ALLOCATOR] CUSTOM FIT, NULL (with no change) if the heap range has no enough space
			va = kheap_alloc_pages(ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE);
		}
	}
	release_kspinlock(&kheapLock);

	return va;
}

void kfree(void* virtual_address)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [7] kfree
	//Your code is here
	//Comment the following line
	//panic("kfree() not implemented");

	/*EFFICIENT IMPLEMENTATION ~O(#FREE BLOCKS + #FREED PAGES) IS REQUIRED */

	uint32 addr = (uint32)virtual_address;
	bool isInvalid = 0;

	//Protect the shared heap data (buddy lists, free areas, break, reverse map)
	acquire_kspinlock(&kheapLock);
	{
		if (addr < kheapPageAllocStart || addr >= kheapPageAllocBreak)
		{
			//outside the used area of the heap
			isInvalid = 1;
		}
		else
		{
			int perm = pt_get_page_permissions(ptr_page_directory, addr);
			if (perm & PERM_BUDDY_PAGE)
			{
				//[BLOCK ALLOCATOR] a block's address is always after its metadata inside the page
				//(may call delete_buddy_space() while the lock is held)
				if ((addr & (PAGE_SIZE - 1)) < META_DATA_SIZE)
					isInvalid = 1;
				else
					free_block(virtual_address);
			}
			else
			{
				//[PAGE ALLOCATOR] must be the start of an allocated area
				uint32 idx = (addr - KERNEL_HEAP_START) / PAGE_SIZE;
				if ((addr & (PAGE_SIZE - 1)) != 0 || kheapAllocPages[idx] == 0)
				{
					isInvalid = 1;
				}
				else
				{
					//free the frames (page tables are kept), then merge with the adjacent free areas / move the break down
					uint32 numPages = kheapAllocPages[idx];
					kheap_unmap_pages(idx, numPages);
					kheap_add_free_area(idx, numPages);
				}
			}
		}
	}
	release_kspinlock(&kheapLock);

	//panic after releasing the lock so that the heap stays usable if the panic returns to the prompt
	if (isInvalid)
		panic("kfree: invalid address %x", addr);
}

unsigned int kheap_physical_address(unsigned int virtual_address)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [8] kheap_physical_address
	//Your code is here
	//Comment the following line
	//panic("kheap_physical_address() is not implemented yet...!!");

	/*EFFICIENT IMPLEMENTATION ~O(1) IS REQUIRED */

	//Lock-free on purpose: it only reads one directory entry and one table entry (O(1)) and it is
	//called from other critical sections (e.g. get_page_table)
	uint32 *ptr_table = NULL;
	get_page_table(ptr_page_directory, virtual_address, &ptr_table);
	if (ptr_table == NULL)
		return 0;

	uint32 entry = ptr_table[PTX(virtual_address)];
	if ((entry & PERM_PRESENT) != PERM_PRESENT)
		return 0;

	//frame address + offset inside the page
	return EXTRACT_ADDRESS(entry) + (virtual_address & (PAGE_SIZE - 1));
}

unsigned int kheap_virtual_address(unsigned int physical_address)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [9] kheap_virtual_address
	//Your code is here
	//Comment the following line
	//panic("kheap_virtual_address() is not implemented yet...!!");

	/*EFFICIENT IMPLEMENTATION ~O(1) IS REQUIRED */

	//Lock-free on purpose: it only reads one entry (O(1)) of the reverse map and it is called from other
	//critical sections (e.g. get_page_table)
	uint32 frameNum = PPN(physical_address);
	if (frameNum >= number_of_frames || frameNum >= KHEAP_MAX_FRAMES)
		return 0;

	//virtual address (page base) of the heap page mapped on this frame, 0 if none
	uint32 pageVA = kheapFrameToVA[frameNum];
	if (pageVA == 0)
		return 0;

	//The entry may be stale (e.g. the frame was freed by an un-map done outside kfree/delete_buddy_space):
	//accept it only if that page is still mapped on this very frame (compare page-aligned addresses, O(1))
	if (kheap_physical_address(pageVA) != (physical_address & ~(PAGE_SIZE - 1)))
		return 0;

	//page base + offset inside the page
	return pageVA + (physical_address & (PAGE_SIZE - 1));
}

//=================================================================================//
//============================== BONUS FUNCTION ===================================//
//=================================================================================//
// krealloc():

//	Attempts to resize the allocated space at "virtual_address" to "new_size" bytes,
//	possibly moving it in the heap.
//	If successful, returns the new virtual_address, in which case the old virtual_address must no longer be accessed.
//	On failure, returns a null pointer, and the old virtual_address remains valid.

//	A call with virtual_address = null is equivalent to kmalloc().
//	A call with new_size = zero is equivalent to kfree().
void *krealloc(void *virtual_address, uint32 new_size)
{
	//TODO: [PROJECT'26.BONUS#1] KERNEL REALLOC - krealloc
	//Your code is here
	//Comment the following line
	panic("krealloc() is not implemented yet...!!");
}
