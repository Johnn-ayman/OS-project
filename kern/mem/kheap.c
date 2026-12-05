#include "kheap.h"

#include <inc/memlayout.h>
#include <inc/string.h>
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
#define PERM_BUDDY_PAGE 0x800

#define KHEAP_MAX_FRAMES (0x80000000/PAGE_SIZE)

struct KHeapFreeArea {
  uint32 numPages;
  LIST_ENTRY(KHeapFreeArea) prev_next_info;
};
LIST_HEAD(KHeapFreeAreaList, KHeapFreeArea);

static struct kspinlock kheapLock;
static struct KHeapFreeAreaList kheapFreeAreas;
static struct KHeapFreeArea kheapAreaNodes[ NUM_OF_KHEAP_PAGES ];
static uint32 kheapAllocPages[ NUM_OF_KHEAP_PAGES ];
static uint32 kheapFrameToVA[ KHEAP_MAX_FRAMES ];

static void kheap_add_free_area(uint32 startIdx, uint32 numPages) {
  struct KHeapFreeArea * prev = NULL;
  struct KHeapFreeArea * next = LIST_FIRST(&kheapFreeAreas);
  while (next != NULL && (uint32)(next - kheapAreaNodes) < startIdx) {
    prev = next;
    next = LIST_NEXT(next);
  }

  uint32 start = startIdx;
  uint32 count = numPages;
  struct KHeapFreeArea * after = prev;
  if (prev != NULL && (uint32)(prev - kheapAreaNodes) + prev->numPages == start) {
    start = (uint32)(prev - kheapAreaNodes);
    count += prev->numPages;
    after = LIST_PREV(prev);
    LIST_REMOVE(&kheapFreeAreas, prev);
  }
  if (next != NULL && start + count == (uint32)(next - kheapAreaNodes)) {
    count += next->numPages;
    LIST_REMOVE(&kheapFreeAreas, next);
  }

  if (KERNEL_HEAP_START + (start + count) * PAGE_SIZE == kheapPageAllocBreak) {
    kheapPageAllocBreak = KERNEL_HEAP_START + start * PAGE_SIZE;
    return;
  }

  struct KHeapFreeArea * area = &kheapAreaNodes[ start ];
  area->numPages = count;
  if (after == NULL) {
    LIST_INSERT_HEAD(&kheapFreeAreas, area);
  } else {
    LIST_INSERT_AFTER(&kheapFreeAreas, after, area);
  }
}

static void * kheap_alloc_pages(uint32 numPages) {
  struct KHeapFreeArea * area;
  struct KHeapFreeArea * chosen = NULL;
  struct KHeapFreeArea * worst = NULL;
  uint32 startIdx;

  for (area = LIST_FIRST(&kheapFreeAreas); area != NULL; area = LIST_NEXT(area)) {
    if (area->numPages == numPages) {
      chosen = area;
      break;
    }
    if (area->numPages > numPages && (worst == NULL || area->numPages > worst->numPages)) {
      worst = area;
    }
  }
  if (chosen == NULL)
    chosen = worst;
  if (chosen != NULL) {
    startIdx = (uint32)(chosen - kheapAreaNodes);
    uint32 remaining = chosen->numPages - numPages;
    struct KHeapFreeArea * prev = LIST_PREV(chosen);
    LIST_REMOVE(&kheapFreeAreas, chosen);
    if (remaining > 0) {
      struct KHeapFreeArea * rest = &kheapAreaNodes[ startIdx + numPages ];
      rest->numPages = remaining;
      if (prev == NULL) {
        LIST_INSERT_HEAD(&kheapFreeAreas, rest);
      } else {
        LIST_INSERT_AFTER(&kheapFreeAreas, prev, rest);
      }
    }
  } else {
    uint32 availPages = (KERNEL_HEAP_MAX - kheapPageAllocBreak) / PAGE_SIZE;
    if (numPages > availPages)
      return NULL;
    startIdx = (kheapPageAllocBreak - KERNEL_HEAP_START) / PAGE_SIZE;
    kheapPageAllocBreak += numPages * PAGE_SIZE;
  }

  for (uint32 p = 0; p < numPages; ++p) {
    uint32 va = KERNEL_HEAP_START + (startIdx + p) * PAGE_SIZE;
    struct FrameInfo * ptr_fi = NULL;
    allocate_frame(&ptr_fi);
    map_frame(ptr_page_directory, ptr_fi, va, PERM_WRITEABLE);

    uint32 frameNum = to_frame_number(ptr_fi);
    if (frameNum >= KHEAP_MAX_FRAMES)
      panic("kheap: physical frame #%d is beyond the capacity of the reverse map (%d frames)", frameNum, KHEAP_MAX_FRAMES);
    kheapFrameToVA[ frameNum ] = va;
  }
  kheapAllocPages[ startIdx ] = numPages;

  return (void *)(KERNEL_HEAP_START + startIdx * PAGE_SIZE);
}

static void kheap_unmap_pages(uint32 startIdx, uint32 numPages) {
  for (uint32 p = 0; p < numPages; ++p) {
    uint32 va = KERNEL_HEAP_START + (startIdx + p) * PAGE_SIZE;
    uint32 * ptr_table = NULL;
    struct FrameInfo * ptr_fi = get_frame_info(ptr_page_directory, va, &ptr_table);
    if (ptr_fi != NULL) {
      uint32 frameNum = to_frame_number(ptr_fi);
      if (frameNum < KHEAP_MAX_FRAMES && kheapFrameToVA[ frameNum ] == va)
        kheapFrameToVA[ frameNum ] = 0;
      unmap_frame(ptr_page_directory, va);
      invlpg((void *)va);
    }
  }
  kheapAllocPages[ startIdx ] = 0;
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

  bool lock_already_held = holding_kspinlock(&kheapLock);
  if (!lock_already_held) {
    acquire_kspinlock(&kheapLock);
  }

  void * va = kheap_alloc_pages(1);
  if (va != NULL) {
    pt_set_page_permissions(ptr_page_directory, (uint32)va, PERM_BUDDY_PAGE, 0);
  }

  if (!lock_already_held) {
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

  bool lock_already_held = holding_kspinlock(&kheapLock);
  if (!lock_already_held) {
    acquire_kspinlock(&kheapLock);
  }

  uint32 addr = (uint32)va;
  bool isInvalid = 1;
  if (addr >= kheapPageAllocStart && addr < kheapPageAllocBreak && (addr & (PAGE_SIZE - 1)) == 0) {
    int perm = pt_get_page_permissions(ptr_page_directory, addr);
    if (perm != -1 && (perm & PERM_BUDDY_PAGE) && kheapAllocPages[ (addr - KERNEL_HEAP_START) / PAGE_SIZE ] == 1)
      isInvalid = 0;
  }
  if (!isInvalid) {
    uint32 idx = (addr - KERNEL_HEAP_START) / PAGE_SIZE;
    kheap_unmap_pages(idx, 1);
    pt_set_page_permissions(ptr_page_directory, addr, 0, PERM_BUDDY_PAGE);
    kheap_add_free_area(idx, 1);
  }

  if (!lock_already_held) {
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

  void * va = NULL;

  acquire_kspinlock(&kheapLock);
  {
    if (size <= DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE) {
      va = alloc_block(size);
    } else if (size <= KERNEL_HEAP_MAX - KERNEL_HEAP_START) {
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

  acquire_kspinlock(&kheapLock);
  {
    if (addr < kheapPageAllocStart || addr >= kheapPageAllocBreak) {
      isInvalid = 1;
    } else {
      int perm = pt_get_page_permissions(ptr_page_directory, addr);
      if (perm & PERM_BUDDY_PAGE) {
        if ((addr & (PAGE_SIZE - 1)) < META_DATA_SIZE)
          isInvalid = 1;
        else
          free_block(virtual_address);
      } else {
        uint32 idx = (addr - KERNEL_HEAP_START) / PAGE_SIZE;
        if ((addr & (PAGE_SIZE - 1)) != 0 || kheapAllocPages[ idx ] == 0) {
          isInvalid = 1;
        } else {
          uint32 numPages = kheapAllocPages[ idx ];
          kheap_unmap_pages(idx, numPages);
          kheap_add_free_area(idx, numPages);
        }
      }
    }
  }
  release_kspinlock(&kheapLock);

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

  uint32 * ptr_table = NULL;
  get_page_table(ptr_page_directory, virtual_address, &ptr_table);
  if (ptr_table == NULL)
    return 0;

  uint32 entry = ptr_table[ PTX(virtual_address) ];
  if ((entry & PERM_PRESENT) != PERM_PRESENT)
    return 0;

  return EXTRACT_ADDRESS(entry) + (virtual_address & (PAGE_SIZE - 1));
}

unsigned int kheap_virtual_address(unsigned int physical_address)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [9] kheap_virtual_address
	//Your code is here
	//Comment the following line
	//panic("kheap_virtual_address() is not implemented yet...!!");

	/*EFFICIENT IMPLEMENTATION ~O(1) IS REQUIRED */

  uint32 frameNum = PPN(physical_address);
  if (frameNum >= number_of_frames || frameNum >= KHEAP_MAX_FRAMES)
    return 0;
  uint32 pageVA = kheapFrameToVA[ frameNum ];
  if (pageVA == 0)
    return 0;

  if (kheap_physical_address(pageVA) != (physical_address & ~(PAGE_SIZE - 1)))
    return 0;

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
	//panic("krealloc() is not implemented yet...!!");

  if (virtual_address == NULL)
    return kmalloc(new_size);
  if (new_size == 0) {
    kfree(virtual_address);
    return NULL;
  }

  uint32 addr = (uint32)virtual_address;
  void * newVA = NULL;
  uint32 oldSize = 0;
  bool isInvalid = 0;
  bool isDone = 0;
  acquire_kspinlock(&kheapLock);
  {
    if (addr < kheapPageAllocStart || addr >= kheapPageAllocBreak) {
      isInvalid = 1;
    } else if (pt_get_page_permissions(ptr_page_directory, addr) & PERM_BUDDY_PAGE) {
      struct BlockMetaData * blk = (struct BlockMetaData *)(addr - META_DATA_SIZE);
      if ((addr & (PAGE_SIZE - 1)) < META_DATA_SIZE || blk->is_free) {
        isInvalid = 1;
      } else if (new_size <= DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE) {
        newVA = realloc_block(virtual_address, new_size);
        isDone = 1;
      } else {
        oldSize = get_block_size(virtual_address) - META_DATA_SIZE;
      }
    } else {
      uint32 idx = (addr - KERNEL_HEAP_START) / PAGE_SIZE;
      if ((addr & (PAGE_SIZE - 1)) != 0 || kheapAllocPages[ idx ] == 0) {
        isInvalid = 1;
      } else {
        uint32 oldPages = kheapAllocPages[ idx ];
        oldSize = oldPages * PAGE_SIZE;
        if (new_size > DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE && new_size <= KERNEL_HEAP_MAX - KERNEL_HEAP_START) {
          uint32 newPages = ROUNDUP(new_size, PAGE_SIZE) / PAGE_SIZE;
          if (newPages == oldPages) {
            newVA = virtual_address;
            isDone = 1;
          } else if (newPages < oldPages) {
            kheap_unmap_pages(idx + newPages, oldPages - newPages);
            kheapAllocPages[ idx ] = newPages;
            kheap_add_free_area(idx + newPages, oldPages - newPages);
            newVA = virtual_address;
            isDone = 1;
          }
        }
      }
    }
  }
  release_kspinlock(&kheapLock);

  if (isInvalid)
    return NULL;
  if (isDone)
    return newVA;

  newVA = kmalloc(new_size);
  if (newVA == NULL)
    return NULL;
  memcpy(newVA, virtual_address, (oldSize < new_size) ? oldSize : new_size);
  kfree(virtual_address);

  return newVA;
}
