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
// TODO: [PROJECT'26.GM#2] KERNEL HEAP - [0] GIVEN FUNCTIONS
//==============================================
// [1] INITIALIZE KERNEL HEAP:
//==============================================
void kheap_init()
{
  //==================================================================================
  // DON'T CHANGE THESE LINES==========================================================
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
#define PERM_BUDDY_PG 0x800

#define KH_FRAMES_LIMIT (0x80000000 / PAGE_SIZE)

struct kehHole
{
  uint32 HolePGS;
  LIST_ENTRY(kehHole)
  prev_next_info;
};
LIST_HEAD(KehHole_lst, kehHole);

static struct kspinlock KehLck;
static struct KehHole_lst ST_Kehole;
static struct kehHole KehHoleNods[NUM_OF_KHEAP_PAGES];
static uint32 KehRunLen[NUM_OF_KHEAP_PAGES];
static uint32 KehFrame_VA[KH_FRAMES_LIMIT];

static void KehputHole(uint32 PutKehIdX, uint32 PutKehPGS)
{
  struct kehHole *befKehHole = NULL;
  struct kehHole *aftKehHol = LIST_FIRST(&ST_Kehole);
  while (aftKehHol != NULL && (uint32)(aftKehHol - KehHoleNods) < PutKehIdX)
  {
    befKehHole = aftKehHol;
    aftKehHol = LIST_NEXT(aftKehHol);
  }

  uint32 joinKehIdX = PutKehIdX;
  uint32 joinKehPgs = PutKehPGS;
  struct kehHole *anchorKehHole = befKehHole;
  if (befKehHole != NULL && (uint32)(befKehHole - KehHoleNods) + befKehHole->HolePGS == joinKehIdX)
  {
    joinKehIdX = (uint32)(befKehHole - KehHoleNods);
    joinKehPgs += befKehHole->HolePGS;
    anchorKehHole = LIST_PREV(befKehHole);
    LIST_REMOVE(&ST_Kehole, befKehHole);
  }
  if (aftKehHol != NULL && joinKehIdX + joinKehPgs == (uint32)(aftKehHol - KehHoleNods))
  {
    joinKehPgs += aftKehHol->HolePGS;
    LIST_REMOVE(&ST_Kehole, aftKehHol);
  }

  if (KERNEL_HEAP_START + (joinKehIdX + joinKehPgs) * PAGE_SIZE == kheapPageAllocBreak)
  {
    kheapPageAllocBreak = KERNEL_HEAP_START + joinKehIdX * PAGE_SIZE;
    return;
  }

  struct kehHole *madeKehHole = &KehHoleNods[joinKehIdX];
  madeKehHole->HolePGS = joinKehPgs;
  if (anchorKehHole == NULL)
  {
    LIST_INSERT_HEAD(&ST_Kehole, madeKehHole);
  }
  else
  {
    LIST_INSERT_AFTER(&ST_Kehole, anchorKehHole, madeKehHole);
  }
}

static void *khTakePages(uint32 takeKehPgs)
{
  struct kehHole *scanKehHoleIT;
  struct kehHole *fitKehHole = NULL;
  struct kehHole *bigKehHole = NULL;
  uint32 takeKehIdX;

  for (scanKehHoleIT = LIST_FIRST(&ST_Kehole); scanKehHoleIT != NULL; scanKehHoleIT = LIST_NEXT(scanKehHoleIT))
  {
    if (scanKehHoleIT->HolePGS == takeKehPgs)
    {
      fitKehHole = scanKehHoleIT;
      break;
    }
    if (scanKehHoleIT->HolePGS > takeKehPgs && (bigKehHole == NULL || scanKehHoleIT->HolePGS > bigKehHole->HolePGS))
    {
      bigKehHole = scanKehHoleIT;
    }
  }
  if (fitKehHole == NULL)
    fitKehHole = bigKehHole;
  if (fitKehHole != NULL)
  {
    takeKehIdX = (uint32)(fitKehHole - KehHoleNods);
    uint32 leftKehPgs = fitKehHole->HolePGS - takeKehPgs;
    struct kehHole *prevKehHole = LIST_PREV(fitKehHole);
    LIST_REMOVE(&ST_Kehole, fitKehHole);
    if (leftKehPgs > 0)
    {
      struct kehHole *tailKehHole = &KehHoleNods[takeKehIdX + takeKehPgs];
      tailKehHole->HolePGS = leftKehPgs;
      if (prevKehHole == NULL)
      {
        LIST_INSERT_HEAD(&ST_Kehole, tailKehHole);
      }
      else
      {
        LIST_INSERT_AFTER(&ST_Kehole, prevKehHole, tailKehHole);
      }
    }
  }
  else
  {
    uint32 roomKehPgs = (KERNEL_HEAP_MAX - kheapPageAllocBreak) / PAGE_SIZE;
    if (takeKehPgs > roomKehPgs)
      return NULL;
    takeKehIdX = (kheapPageAllocBreak - KERNEL_HEAP_START) / PAGE_SIZE;
    kheapPageAllocBreak += takeKehPgs * PAGE_SIZE;
  }

  for (uint32 mapKehPgIt = 0; mapKehPgIt < takeKehPgs; ++mapKehPgIt)
  {
    uint32 mapKehVA = KERNEL_HEAP_START + (takeKehIdX + mapKehPgIt) * PAGE_SIZE;
    struct FrameInfo *newKehFrm = NULL;
    allocate_frame(&newKehFrm);
    map_frame(ptr_page_directory, newKehFrm, mapKehVA, PERM_WRITEABLE);

    uint32 newKehFrmNo = to_frame_number(newKehFrm);
    if (newKehFrmNo >= KH_FRAMES_LIMIT)
      panic("kheap: physical frame #%d is beyond the capacity of the reverse map (%d frames)", newKehFrmNo, KH_FRAMES_LIMIT);
    KehFrame_VA[newKehFrmNo] = mapKehVA;
  }
  KehRunLen[takeKehIdX] = takeKehPgs;

  return (void *)(KERNEL_HEAP_START + takeKehIdX * PAGE_SIZE);
}

static void kehDropPages(uint32 dropKehIdX, uint32 dropKehPgs)
{
  for (uint32 dropKehPgIt = 0; dropKehPgIt < dropKehPgs; ++dropKehPgIt)
  {
    uint32 dropKehVA = KERNEL_HEAP_START + (dropKehIdX + dropKehPgIt) * PAGE_SIZE;
    uint32 *dropKehTbl = NULL;
    struct FrameInfo *dropKehFrm = get_frame_info(ptr_page_directory, dropKehVA, &dropKehTbl);
    if (dropKehFrm != NULL)
    {
      uint32 dropKehFrmNo = to_frame_number(dropKehFrm);
      if (dropKehFrmNo < KH_FRAMES_LIMIT && KehFrame_VA[dropKehFrmNo] == dropKehVA)
        KehFrame_VA[dropKehFrmNo] = 0;
      unmap_frame(ptr_page_directory, dropKehVA);
      invlpg((void *)dropKehVA);
    }
  }
  KehRunLen[dropKehIdX] = 0;
}

/**************************************************/
/* BLOCK ALLOCATOR */
/**************************************************/
void *create_buddy_space()
{
  // TODO: [PROJECT'26.GM#2] KERNEL HEAP - [4] create_buddy_space
  // Your code is here
  // Comment the following line
  // panic("create_buddy_space() not implemented");

  bool mkKehHadLk = holding_kspinlock(&KehLck);
  if (!mkKehHadLk)
  {
    acquire_kspinlock(&KehLck);
  }

  void *budKehPgVA = khTakePages(1);
  if (budKehPgVA != NULL)
  {
    pt_set_page_permissions(ptr_page_directory, (uint32)budKehPgVA, PERM_BUDDY_PG, 0);
  }

  if (!mkKehHadLk)
  {
    release_kspinlock(&KehLck);
  }

  return budKehPgVA;
}

void delete_buddy_space(void *va)
{
  // TODO: [PROJECT'26.GM#2] KERNEL HEAP - [5] delete_buddy_space
  // Your code is here
  // Comment the following line
  // panic("delete_buddy_space() not implemented");

  bool rmKehHadLk = holding_kspinlock(&KehLck);
  if (!rmKehHadLk)
  {
    acquire_kspinlock(&KehLck);
  }

  uint32 budKehAddr = (uint32)va;
  bool badKehBud = 1;
  if (budKehAddr >= kheapPageAllocStart && budKehAddr < kheapPageAllocBreak && (budKehAddr & (PAGE_SIZE - 1)) == 0)
  {
    int budKehPerm = pt_get_page_permissions(ptr_page_directory, budKehAddr);
    if (budKehPerm != -1 && (budKehPerm & PERM_BUDDY_PG) && KehRunLen[(budKehAddr - KERNEL_HEAP_START) / PAGE_SIZE] == 1)
      badKehBud = 0;
  }
  if (!badKehBud)
  {
    uint32 budKehIdX = (budKehAddr - KERNEL_HEAP_START) / PAGE_SIZE;
    kehDropPages(budKehIdX, 1);
    pt_set_page_permissions(ptr_page_directory, budKehAddr, 0, PERM_BUDDY_PG);
    KehputHole(budKehIdX, 1);
  }

  if (!rmKehHadLk)
  {
    release_kspinlock(&KehLck);
  }
  if (badKehBud)
    panic("delete_buddy_space: invalid buddy page address %x", budKehAddr);
}

/**************************************************/
/* PAGE ALLOCATOR */
/**************************************************/
void *kmalloc(unsigned int size)
{
  // TODO: [PROJECT'26.GM#2] KERNEL HEAP - [6] kmalloc
  // Your code is here
  // Comment the following line
  // kpanic_into_prompt("kmalloc() is not implemented yet...!!");

  /*EFFICIENT IMPLEMENTATION ~O(#FREE BLOCKS + #ALLOCATED PAGES) IS REQUIRED */

  void *gotKehVA = NULL;

  acquire_kspinlock(&KehLck);
  {
    if (size <= DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE)
    {
      gotKehVA = alloc_block(size);
    }
    else if (size <= KERNEL_HEAP_MAX - KERNEL_HEAP_START)
    {
      gotKehVA = khTakePages(ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE);
    }
  }
  release_kspinlock(&KehLck);

  return gotKehVA;
}

void kfree(void *virtual_address)
{
  // TODO: [PROJECT'26.GM#2] KERNEL HEAP - [7] kfree
  // Your code is here
  // Comment the following line
  // panic("kfree() not implemented");

  /*EFFICIENT IMPLEMENTATION ~O(#FREE BLOCKS + #FREED PAGES) IS REQUIRED */

  uint32 freeKehAddr = (uint32)virtual_address;
  bool badKehFree = 0;

  acquire_kspinlock(&KehLck);
  {
    if (freeKehAddr < kheapPageAllocStart || freeKehAddr >= kheapPageAllocBreak)
    {
      badKehFree = 1;
    }
    else
    {
      int freeKehPerm = pt_get_page_permissions(ptr_page_directory, freeKehAddr);
      if (freeKehPerm & PERM_BUDDY_PG)
      {
        if ((freeKehAddr & (PAGE_SIZE - 1)) < META_DATA_SIZE)
          badKehFree = 1;
        else
          free_block(virtual_address);
      }
      else
      {
        uint32 freeKehIdX = (freeKehAddr - KERNEL_HEAP_START) / PAGE_SIZE;
        if ((freeKehAddr & (PAGE_SIZE - 1)) != 0 || KehRunLen[freeKehIdX] == 0)
        {
          badKehFree = 1;
        }
        else
        {
          uint32 freeKehPgs = KehRunLen[freeKehIdX];
          kehDropPages(freeKehIdX, freeKehPgs);
          KehputHole(freeKehIdX, freeKehPgs);
        }
      }
    }
  }
  release_kspinlock(&KehLck);

  if (badKehFree)
    panic("kfree: invalid address %x", freeKehAddr);
}

unsigned int kheap_physical_address(unsigned int virtual_address)
{
  // TODO: [PROJECT'26.GM#2] KERNEL HEAP - [8] kheap_physical_address
  // Your code is here
  // Comment the following line
  // panic("kheap_physical_address() is not implemented yet...!!");

  /*EFFICIENT IMPLEMENTATION ~O(1) IS REQUIRED */

  uint32 *paKehTbl = NULL;
  get_page_table(ptr_page_directory, virtual_address, &paKehTbl);
  if (paKehTbl == NULL)
    return 0;

  uint32 paKehEntry = paKehTbl[PTX(virtual_address)];
  if ((paKehEntry & PERM_PRESENT) != PERM_PRESENT)
    return 0;

  return EXTRACT_ADDRESS(paKehEntry) + (virtual_address & (PAGE_SIZE - 1));
}

unsigned int kheap_virtual_address(unsigned int physical_address)
{
  // TODO: [PROJECT'26.GM#2] KERNEL HEAP - [9] kheap_virtual_address
  // Your code is here
  // Comment the following line
  // panic("kheap_virtual_address() is not implemented yet...!!");

  /*EFFICIENT IMPLEMENTATION ~O(1) IS REQUIRED */

  uint32 vaKehFrmNo = PPN(physical_address);
  if (vaKehFrmNo >= number_of_frames || vaKehFrmNo >= KH_FRAMES_LIMIT)
    return 0;
  uint32 ownerKehPgVA = KehFrame_VA[vaKehFrmNo];
  if (ownerKehPgVA == 0)
    return 0;

  if (kheap_physical_address(ownerKehPgVA) != (physical_address & ~(PAGE_SIZE - 1)))
    return 0;

  return ownerKehPgVA + (physical_address & (PAGE_SIZE - 1));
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
  // TODO: [PROJECT'26.BONUS#1] KERNEL REALLOC - krealloc
  // Your code is here
  // Comment the following line
  panic("krealloc() is not implemented yet...!!");
}
