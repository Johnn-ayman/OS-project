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
#define PERM_BUDDY_PG_HM 0x800

#define KH_FRAMES_LIMIT_HM (0x80000000/PAGE_SIZE)

struct KhHole_hm {
  uint32 holePgs_hm;
  LIST_ENTRY(KhHole_hm) prev_next_info;
};
LIST_HEAD(KhHoleList_hm, KhHole_hm);

static struct kspinlock gs_khLk_hm;
static struct KhHoleList_hm gs_khHoles_hm;
static struct KhHole_hm gs_khHoleNodes_hm[ NUM_OF_KHEAP_PAGES ];
static uint32 gs_khRunLen_hm[ NUM_OF_KHEAP_PAGES ];
static uint32 gs_khFrameVA_hm[ KH_FRAMES_LIMIT_HM ];

static void khPutHole_hm(uint32 putIdx_hm, uint32 putPgs_hm) {
  struct KhHole_hm * befHole_hm = NULL;
  struct KhHole_hm * aftHoleIt_hm = LIST_FIRST(&gs_khHoles_hm);
  while (aftHoleIt_hm != NULL && (uint32)(aftHoleIt_hm - gs_khHoleNodes_hm) < putIdx_hm) {
    befHole_hm = aftHoleIt_hm;
    aftHoleIt_hm = LIST_NEXT(aftHoleIt_hm);
  }

  uint32 joinIdx_hm = putIdx_hm;
  uint32 joinPgs_hm = putPgs_hm;
  struct KhHole_hm * anchorHole_hm = befHole_hm;
  if (befHole_hm != NULL && (uint32)(befHole_hm - gs_khHoleNodes_hm) + befHole_hm->holePgs_hm == joinIdx_hm) {
    joinIdx_hm = (uint32)(befHole_hm - gs_khHoleNodes_hm);
    joinPgs_hm += befHole_hm->holePgs_hm;
    anchorHole_hm = LIST_PREV(befHole_hm);
    LIST_REMOVE(&gs_khHoles_hm, befHole_hm);
  }
  if (aftHoleIt_hm != NULL && joinIdx_hm + joinPgs_hm == (uint32)(aftHoleIt_hm - gs_khHoleNodes_hm)) {
    joinPgs_hm += aftHoleIt_hm->holePgs_hm;
    LIST_REMOVE(&gs_khHoles_hm, aftHoleIt_hm);
  }

  if (KERNEL_HEAP_START + (joinIdx_hm + joinPgs_hm) * PAGE_SIZE == kheapPageAllocBreak) {
    kheapPageAllocBreak = KERNEL_HEAP_START + joinIdx_hm * PAGE_SIZE;
    return;
  }

  struct KhHole_hm * madeHole_hm = &gs_khHoleNodes_hm[ joinIdx_hm ];
  madeHole_hm->holePgs_hm = joinPgs_hm;
  if (anchorHole_hm == NULL) {
    LIST_INSERT_HEAD(&gs_khHoles_hm, madeHole_hm);
  } else {
    LIST_INSERT_AFTER(&gs_khHoles_hm, anchorHole_hm, madeHole_hm);
  }
}

static void * khTakePages_hm(uint32 takePgs_hm) {
  struct KhHole_hm * scanHoleIt_hm;
  struct KhHole_hm * fitHole_hm = NULL;
  struct KhHole_hm * bigHole_hm = NULL;
  uint32 takeIdx_hm;

  for (scanHoleIt_hm = LIST_FIRST(&gs_khHoles_hm); scanHoleIt_hm != NULL; scanHoleIt_hm = LIST_NEXT(scanHoleIt_hm)) {
    if (scanHoleIt_hm->holePgs_hm == takePgs_hm) {
      fitHole_hm = scanHoleIt_hm;
      break;
    }
    if (scanHoleIt_hm->holePgs_hm > takePgs_hm && (bigHole_hm == NULL || scanHoleIt_hm->holePgs_hm > bigHole_hm->holePgs_hm)) {
      bigHole_hm = scanHoleIt_hm;
    }
  }
  if (fitHole_hm == NULL)
    fitHole_hm = bigHole_hm;
  if (fitHole_hm != NULL) {
    takeIdx_hm = (uint32)(fitHole_hm - gs_khHoleNodes_hm);
    uint32 leftPgs_hm = fitHole_hm->holePgs_hm - takePgs_hm;
    struct KhHole_hm * prevHole_hm = LIST_PREV(fitHole_hm);
    LIST_REMOVE(&gs_khHoles_hm, fitHole_hm);
    if (leftPgs_hm > 0) {
      struct KhHole_hm * tailHole_hm = &gs_khHoleNodes_hm[ takeIdx_hm + takePgs_hm ];
      tailHole_hm->holePgs_hm = leftPgs_hm;
      if (prevHole_hm == NULL) {
        LIST_INSERT_HEAD(&gs_khHoles_hm, tailHole_hm);
      } else {
        LIST_INSERT_AFTER(&gs_khHoles_hm, prevHole_hm, tailHole_hm);
      }
    }
  } else {
    uint32 roomPgs_hm = (KERNEL_HEAP_MAX - kheapPageAllocBreak) / PAGE_SIZE;
    if (takePgs_hm > roomPgs_hm)
      return NULL;
    takeIdx_hm = (kheapPageAllocBreak - KERNEL_HEAP_START) / PAGE_SIZE;
    kheapPageAllocBreak += takePgs_hm * PAGE_SIZE;
  }

  for (uint32 mapPgIt_hm = 0; mapPgIt_hm < takePgs_hm; ++mapPgIt_hm) {
    uint32 mapVA_hm = KERNEL_HEAP_START + (takeIdx_hm + mapPgIt_hm) * PAGE_SIZE;
    struct FrameInfo * newFrm_hm = NULL;
    allocate_frame(&newFrm_hm);
    map_frame(ptr_page_directory, newFrm_hm, mapVA_hm, PERM_WRITEABLE);

    uint32 newFrmNo_hm = to_frame_number(newFrm_hm);
    if (newFrmNo_hm >= KH_FRAMES_LIMIT_HM)
      panic("kheap: physical frame #%d is beyond the capacity of the reverse map (%d frames)", newFrmNo_hm, KH_FRAMES_LIMIT_HM);
    gs_khFrameVA_hm[ newFrmNo_hm ] = mapVA_hm;
  }
  gs_khRunLen_hm[ takeIdx_hm ] = takePgs_hm;

  return (void *)(KERNEL_HEAP_START + takeIdx_hm * PAGE_SIZE);
}

static void khDropPages_hm(uint32 dropIdx_hm, uint32 dropPgs_hm) {
  for (uint32 dropPgIt_hm = 0; dropPgIt_hm < dropPgs_hm; ++dropPgIt_hm) {
    uint32 dropVA_hm = KERNEL_HEAP_START + (dropIdx_hm + dropPgIt_hm) * PAGE_SIZE;
    uint32 * dropTbl_hm = NULL;
    struct FrameInfo * dropFrm_hm = get_frame_info(ptr_page_directory, dropVA_hm, &dropTbl_hm);
    if (dropFrm_hm != NULL) {
      uint32 dropFrmNo_hm = to_frame_number(dropFrm_hm);
      if (dropFrmNo_hm < KH_FRAMES_LIMIT_HM && gs_khFrameVA_hm[ dropFrmNo_hm ] == dropVA_hm)
        gs_khFrameVA_hm[ dropFrmNo_hm ] = 0;
      unmap_frame(ptr_page_directory, dropVA_hm);
      invlpg((void *)dropVA_hm);
    }
  }
  gs_khRunLen_hm[ dropIdx_hm ] = 0;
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

  bool mkHadLk_hm = holding_kspinlock(&gs_khLk_hm);
  if (!mkHadLk_hm) {
    acquire_kspinlock(&gs_khLk_hm);
  }

  void * budPgVA_hm = khTakePages_hm(1);
  if (budPgVA_hm != NULL) {
    pt_set_page_permissions(ptr_page_directory, (uint32)budPgVA_hm, PERM_BUDDY_PG_HM, 0);
  }

  if (!mkHadLk_hm) {
    release_kspinlock(&gs_khLk_hm);
  }

  return budPgVA_hm;
}

void  delete_buddy_space(void *va)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [5] delete_buddy_space
	//Your code is here
	//Comment the following line
	//panic("delete_buddy_space() not implemented");

  bool rmHadLk_hm = holding_kspinlock(&gs_khLk_hm);
  if (!rmHadLk_hm) {
    acquire_kspinlock(&gs_khLk_hm);
  }

  uint32 budAddr_hm = (uint32)va;
  bool badBud_hm = 1;
  if (budAddr_hm >= kheapPageAllocStart && budAddr_hm < kheapPageAllocBreak && (budAddr_hm & (PAGE_SIZE - 1)) == 0) {
    int budPerm_hm = pt_get_page_permissions(ptr_page_directory, budAddr_hm);
    if (budPerm_hm != -1 && (budPerm_hm & PERM_BUDDY_PG_HM) && gs_khRunLen_hm[ (budAddr_hm - KERNEL_HEAP_START) / PAGE_SIZE ] == 1)
      badBud_hm = 0;
  }
  if (!badBud_hm) {
    uint32 budIdx_hm = (budAddr_hm - KERNEL_HEAP_START) / PAGE_SIZE;
    khDropPages_hm(budIdx_hm, 1);
    pt_set_page_permissions(ptr_page_directory, budAddr_hm, 0, PERM_BUDDY_PG_HM);
    khPutHole_hm(budIdx_hm, 1);
  }

  if (!rmHadLk_hm) {
    release_kspinlock(&gs_khLk_hm);
  }
  if (badBud_hm)
    panic("delete_buddy_space: invalid buddy page address %x", budAddr_hm);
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

  void * gotVA_hm = NULL;

  acquire_kspinlock(&gs_khLk_hm);
  {
    if (size <= DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE) {
      gotVA_hm = alloc_block(size);
    } else if (size <= KERNEL_HEAP_MAX - KERNEL_HEAP_START) {
      gotVA_hm = khTakePages_hm(ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE);
    }
  }
  release_kspinlock(&gs_khLk_hm);

  return gotVA_hm;
}

void kfree(void* virtual_address)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [7] kfree
	//Your code is here
	//Comment the following line
	//panic("kfree() not implemented");

	/*EFFICIENT IMPLEMENTATION ~O(#FREE BLOCKS + #FREED PAGES) IS REQUIRED */

  uint32 freeAddr_hm = (uint32)virtual_address;
  bool badFree_hm = 0;

  acquire_kspinlock(&gs_khLk_hm);
  {
    if (freeAddr_hm < kheapPageAllocStart || freeAddr_hm >= kheapPageAllocBreak) {
      badFree_hm = 1;
    } else {
      int freePerm_hm = pt_get_page_permissions(ptr_page_directory, freeAddr_hm);
      if (freePerm_hm & PERM_BUDDY_PG_HM) {
        if ((freeAddr_hm & (PAGE_SIZE - 1)) < META_DATA_SIZE)
          badFree_hm = 1;
        else
          free_block(virtual_address);
      } else {
        uint32 freeIdx_hm = (freeAddr_hm - KERNEL_HEAP_START) / PAGE_SIZE;
        if ((freeAddr_hm & (PAGE_SIZE - 1)) != 0 || gs_khRunLen_hm[ freeIdx_hm ] == 0) {
          badFree_hm = 1;
        } else {
          uint32 freePgs_hm = gs_khRunLen_hm[ freeIdx_hm ];
          khDropPages_hm(freeIdx_hm, freePgs_hm);
          khPutHole_hm(freeIdx_hm, freePgs_hm);
        }
      }
    }
  }
  release_kspinlock(&gs_khLk_hm);

  if (badFree_hm)
    panic("kfree: invalid address %x", freeAddr_hm);
}

unsigned int kheap_physical_address(unsigned int virtual_address)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [8] kheap_physical_address
	//Your code is here
	//Comment the following line
	//panic("kheap_physical_address() is not implemented yet...!!");

	/*EFFICIENT IMPLEMENTATION ~O(1) IS REQUIRED */

  uint32 * paTbl_hm = NULL;
  get_page_table(ptr_page_directory, virtual_address, &paTbl_hm);
  if (paTbl_hm == NULL)
    return 0;

  uint32 paEntry_hm = paTbl_hm[ PTX(virtual_address) ];
  if ((paEntry_hm & PERM_PRESENT) != PERM_PRESENT)
    return 0;

  return EXTRACT_ADDRESS(paEntry_hm) + (virtual_address & (PAGE_SIZE - 1));
}

unsigned int kheap_virtual_address(unsigned int physical_address)
{
	//TODO: [PROJECT'26.GM#2] KERNEL HEAP - [9] kheap_virtual_address
	//Your code is here
	//Comment the following line
	//panic("kheap_virtual_address() is not implemented yet...!!");

	/*EFFICIENT IMPLEMENTATION ~O(1) IS REQUIRED */

  uint32 vaFrmNo_hm = PPN(physical_address);
  if (vaFrmNo_hm >= number_of_frames || vaFrmNo_hm >= KH_FRAMES_LIMIT_HM)
    return 0;
  uint32 ownerPgVA_hm = gs_khFrameVA_hm[ vaFrmNo_hm ];
  if (ownerPgVA_hm == 0)
    return 0;

  if (kheap_physical_address(ownerPgVA_hm) != (physical_address & ~(PAGE_SIZE - 1)))
    return 0;

  return ownerPgVA_hm + (physical_address & (PAGE_SIZE - 1));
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

  uint32 oldAddr_hmB = (uint32)virtual_address;
  void * resVA_hmB = NULL;
  uint32 prevSz_hmB = 0;
  bool badRe_hmB = 0;
  bool reDone_hmB = 0;
  acquire_kspinlock(&gs_khLk_hm);
  {
    if (oldAddr_hmB < kheapPageAllocStart || oldAddr_hmB >= kheapPageAllocBreak) {
      badRe_hmB = 1;
    } else if (pt_get_page_permissions(ptr_page_directory, oldAddr_hmB) & PERM_BUDDY_PG_HM) {
      struct BlockMetaData * smallBlk_hmB = (struct BlockMetaData *)(oldAddr_hmB - META_DATA_SIZE);
      if ((oldAddr_hmB & (PAGE_SIZE - 1)) < META_DATA_SIZE || smallBlk_hmB->is_free) {
        badRe_hmB = 1;
      } else if (new_size <= DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE) {
        resVA_hmB = realloc_block(virtual_address, new_size);
        reDone_hmB = 1;
      } else {
        prevSz_hmB = get_block_size(virtual_address) - META_DATA_SIZE;
      }
    } else {
      uint32 reIdx_hmB = (oldAddr_hmB - KERNEL_HEAP_START) / PAGE_SIZE;
      if ((oldAddr_hmB & (PAGE_SIZE - 1)) != 0 || gs_khRunLen_hm[ reIdx_hmB ] == 0) {
        badRe_hmB = 1;
      } else {
        uint32 prevPgs_hmB = gs_khRunLen_hm[ reIdx_hmB ];
        prevSz_hmB = prevPgs_hmB * PAGE_SIZE;
        if (new_size > DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE && new_size <= KERNEL_HEAP_MAX - KERNEL_HEAP_START) {
          uint32 wantPgs_hmB = ROUNDUP(new_size, PAGE_SIZE) / PAGE_SIZE;
          if (wantPgs_hmB == prevPgs_hmB) {
            resVA_hmB = virtual_address;
            reDone_hmB = 1;
          } else if (wantPgs_hmB < prevPgs_hmB) {
            khDropPages_hm(reIdx_hmB + wantPgs_hmB, prevPgs_hmB - wantPgs_hmB);
            gs_khRunLen_hm[ reIdx_hmB ] = wantPgs_hmB;
            khPutHole_hm(reIdx_hmB + wantPgs_hmB, prevPgs_hmB - wantPgs_hmB);
            resVA_hmB = virtual_address;
            reDone_hmB = 1;
          }
        }
      }
    }
  }
  release_kspinlock(&gs_khLk_hm);

  if (badRe_hmB)
    return NULL;
  if (reDone_hmB)
    return resVA_hmB;

  resVA_hmB = kmalloc(new_size);
  if (resVA_hmB == NULL)
    return NULL;
  memcpy(resVA_hmB, virtual_address, (prevSz_hmB < new_size) ? prevSz_hmB : new_size);
  kfree(virtual_address);

  return resVA_hmB;
}
