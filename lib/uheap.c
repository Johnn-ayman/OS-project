#include <inc/lib.h>

/************************************************************************************/
//==================================================================================//
//============================== GIVEN FUNCTIONS ===================================//
//==================================================================================//
//TODO: [PROJECT'26.IM#2] USER HEAP - [0] GIVEN FUNCTION
int __firstTimeFlag = 1;
void uheap_init()
{
	if(__firstTimeFlag)
	{
		buddy_init();
		uheapPlaceStrategy = sys_get_uheap_strategy();
		uheapPageAllocStart = USER_HEAP_START;
		uheapPageAllocBreak = USER_HEAP_START;
		__firstTimeFlag = 0;
	}
}
/************************************************************************************/

//==================================================================================//
//============================ REQUIRED FUNCTIONS ==================================//
//==================================================================================//

#define UHEAP_ALLOCATED 0x80000000
#define UHEAP_BUDDY 0x40000000
#define UHEAP_SIZE_MASK 0x3FFFFFFF

struct UHeapArea {
  uint32 numPages;
  LIST_ENTRY(UHeapArea) prev_next_info;
};
LIST_HEAD(UHeapAreaList, UHeapArea);

static struct UHeapAreaList uheapFreeAreas;
static struct UHeapArea uheapAreas[ NUM_OF_UHEAP_PAGES ];

static void uheap_add_free_area(uint32 startIdx, uint32 numPages) {
  struct UHeapArea * prev = NULL;
  struct UHeapArea * next = LIST_FIRST(&uheapFreeAreas);
  while (next != NULL && (uint32)(next - uheapAreas) < startIdx) {
    prev = next;
    next = LIST_NEXT(next);
  }

  uint32 start = startIdx;
  uint32 count = numPages;
  struct UHeapArea * after = prev;
  if (prev != NULL && (uint32)(prev - uheapAreas) + prev->numPages == start) {
    start = (uint32)(prev - uheapAreas);
    count += prev->numPages;
    after = LIST_PREV(prev);
    LIST_REMOVE(&uheapFreeAreas, prev);
  }
  if (next != NULL && start + count == (uint32)(next - uheapAreas)) {
    count += next->numPages;
    LIST_REMOVE(&uheapFreeAreas, next);
  }

  if (USER_HEAP_START + (start + count) * PAGE_SIZE == uheapPageAllocBreak) {
    uheapPageAllocBreak = USER_HEAP_START + start * PAGE_SIZE;
    return;
  }

  struct UHeapArea * area = &uheapAreas[ start ];
  area->numPages = count;
  if (after == NULL) {
    LIST_INSERT_HEAD(&uheapFreeAreas, area);
  } else {
    LIST_INSERT_AFTER(&uheapFreeAreas, after, area);
  }
}

static void * uheap_alloc_pages(uint32 numPages) {
  struct UHeapArea * area;
  struct UHeapArea * chosen = NULL;
  struct UHeapArea * worst = NULL;
  uint32 startIdx;

  for (area = LIST_FIRST(&uheapFreeAreas); area != NULL; area = LIST_NEXT(area)) {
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
    startIdx = (uint32)(chosen - uheapAreas);
    uint32 remaining = chosen->numPages - numPages;
    struct UHeapArea * prev = LIST_PREV(chosen);
    LIST_REMOVE(&uheapFreeAreas, chosen);
    if (remaining > 0) {
      struct UHeapArea * rest = &uheapAreas[ startIdx + numPages ];
      rest->numPages = remaining;
      if (prev == NULL) {
        LIST_INSERT_HEAD(&uheapFreeAreas, rest);
      } else {
        LIST_INSERT_AFTER(&uheapFreeAreas, prev, rest);
      }
    }
  } else {
    uint32 availPages = (USER_HEAP_MAX - uheapPageAllocBreak) / PAGE_SIZE;
    if (numPages > availPages)
      return NULL;
    startIdx = (uheapPageAllocBreak - USER_HEAP_START) / PAGE_SIZE;
    uheapPageAllocBreak += numPages * PAGE_SIZE;
  }

  uheapAreas[ startIdx ].numPages = numPages | UHEAP_ALLOCATED;

  return (void *)(USER_HEAP_START + startIdx * PAGE_SIZE);
}

/**************************************************/
/* BLOCK ALLOCATOR */
/**************************************************/
//=================================
// [1] CREATE NEW BUDDY SPACE:
//=================================
void* create_buddy_space()
{
	//TODO: [PROJECT'26.IM#2] USER HEAP - [1] create_buddy_space
	//Your code is here
	//Comment the following line
	//panic("create_buddy_space() is not implemented yet...!!");

  void * va = uheap_alloc_pages(1);
  if (va == NULL)
    return NULL;
  uheapAreas[ ((uint32)va - USER_HEAP_START) / PAGE_SIZE ].numPages |= UHEAP_BUDDY;

  sys_allocate_user_mem((uint32)va, PAGE_SIZE);

  return va;
}
//=================================
// [2] DELETE EXISTING BUDDY SPACE:
//=================================
void  delete_buddy_space(void *va)
{
	//TODO: [PROJECT'26.IM#2] USER HEAP - [2] delete_buddy_space
	//Your code is here
	//Comment the following line
	//panic("delete_buddy_space() is not implemented yet...!!");

  uint32 addr = (uint32)va;
  if (addr < uheapPageAllocStart || addr >= uheapPageAllocBreak || (addr & (PAGE_SIZE - 1)) != 0)
    panic("delete_buddy_space: invalid buddy page address %x", addr);

  uint32 idx = (addr - USER_HEAP_START) / PAGE_SIZE;
  if ((uheapAreas[ idx ].numPages & UHEAP_BUDDY) == 0)
    panic("delete_buddy_space: the page at address %x is not a buddy page", addr);

  sys_free_user_mem(addr, PAGE_SIZE);
  uheapAreas[ idx ].numPages = 0;
  uheap_add_free_area(idx, 1);
}

/**************************************************/
/* PAGE ALLOCATOR */
/**************************************************/
//=================================
// [3] ALLOCATE SPACE IN USER HEAP:
//=================================

void* malloc(uint32 size)
{
	//==============================================================
	//DON'T CHANGE THIS CODE========================================
	uheap_init();
	if (size == 0) return NULL ;
	//==============================================================
	//TODO: [PROJECT'26.IM#2] USER HEAP - [3] malloc
	//Your code is here
	//Comment the following line
	//panic("malloc() is not implemented yet...!!");

  if (size <= DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE) {
    return alloc_block(size);
  }
  if (size > USER_HEAP_MAX - USER_HEAP_START)
    return NULL;

  uint32 numPages = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  void * va = uheap_alloc_pages(numPages);
  if (va == NULL)
    return NULL;

  sys_allocate_user_mem((uint32)va, numPages * PAGE_SIZE);

  return va;
}

//=================================
// [4] FREE SPACE FROM USER HEAP:
//=================================
void free(void* virtual_address)
{
	//TODO: [PROJECT'26.IM#2] USER HEAP - [5] free
	//Your code is here
	//Comment the following line
	//panic("free() is not implemented yet...!!");

  uint32 addr = (uint32)virtual_address;
  if (addr < uheapPageAllocStart || addr >= uheapPageAllocBreak)
    panic("free: invalid address %x", addr);

  uint32 idx = (addr - USER_HEAP_START) / PAGE_SIZE;
  if (uheapAreas[ idx ].numPages & UHEAP_BUDDY) {
    if ((addr & (PAGE_SIZE - 1)) < META_DATA_SIZE)
      panic("free: invalid address %x", addr);
    free_block(virtual_address);
  } else {
    if ((addr & (PAGE_SIZE - 1)) != 0 || (uheapAreas[ idx ].numPages & UHEAP_ALLOCATED) == 0)
      panic("free: invalid address %x", addr);
    uint32 numPages = uheapAreas[ idx ].numPages & UHEAP_SIZE_MASK;
    uheapAreas[ idx ].numPages = 0;
    uheap_add_free_area(idx, numPages);

    sys_free_user_mem(addr, numPages * PAGE_SIZE);
  }
}

static int32 uheapShareIDs[ NUM_OF_UHEAP_PAGES ];

//=================================
// [5] ALLOCATE SHARED VARIABLE:
//=================================
void* smalloc(char *sharedVarName, uint32 size, uint8 isWritable)
{
	//==============================================================
	//DON'T CHANGE THIS CODE========================================
	uheap_init();
	if (size == 0) return NULL ;
	//==============================================================

	//TODO: [PROJECT'26.IM#6] SHARED MEMORY - [3] smalloc
	//Your code is here
	//Comment the following line
	//panic("smalloc() is not implemented yet...!!");

  if (size > USER_HEAP_MAX - USER_HEAP_START)
    return NULL;
  uint32 numPages = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  void * va = uheap_alloc_pages(numPages);
  if (va == NULL)
    return NULL;

  int shareID = sys_create_shared_object(sharedVarName, size, isWritable, va);
  if (shareID < 0) {
    uint32 idx = ((uint32)va - USER_HEAP_START) / PAGE_SIZE;
    uheapAreas[ idx ].numPages = 0;
    uheap_add_free_area(idx, numPages);
    return NULL;
  }

  uheapShareIDs[ ((uint32)va - USER_HEAP_START) / PAGE_SIZE ] = shareID;

  return va;
}

//========================================
// [6] SHARE ON ALLOCATED SHARED VARIABLE:
//========================================
void* sget(int32 ownerEnvID, char *sharedVarName)
{
	//==============================================================
	//DON'T CHANGE THIS CODE========================================
	uheap_init();
	//==============================================================

	//TODO: [PROJECT'26.IM#6] SHARED MEMORY - [5] sget
	//Your code is here
	//Comment the following line
	//panic("sget() is not implemented yet...!!");

  int size = 0;
  int shareID = sys_get_share_info(ownerEnvID, sharedVarName, &size);
  if (shareID < 0 || size <= 0)
    return NULL;
  uint32 numPages = ROUNDUP((uint32)size, PAGE_SIZE) / PAGE_SIZE;
  void * va = uheap_alloc_pages(numPages);
  if (va == NULL)
    return NULL;

  if (sys_get_shared_object(shareID, va) < 0) {
    uint32 idx = ((uint32)va - USER_HEAP_START) / PAGE_SIZE;
    uheapAreas[ idx ].numPages = 0;
    uheap_add_free_area(idx, numPages);
    return NULL;
  }

  uheapShareIDs[ ((uint32)va - USER_HEAP_START) / PAGE_SIZE ] = shareID;

  return va;
}


//==================================================================================//
//============================== BONUS FUNCTIONS ===================================//
//==================================================================================//
//=================================
// FREE SHARED VARIABLE:
//=================================
void sfree(void* virtual_address)
{
	//TODO: [PROJECT'26.BONUS#4] EXIT #2 - [3] Free Shared Variables (sfree)
	//Your code is here
	//Comment the following line
	//panic("sfree() is not implemented yet...!!");

  uint32 addr = (uint32)virtual_address;
  if (addr < uheapPageAllocStart || addr >= uheapPageAllocBreak)
    panic("sfree: invalid address %x", addr);

  uint32 idx = (addr - USER_HEAP_START) / PAGE_SIZE;
  if ((addr & (PAGE_SIZE - 1)) != 0 || (uheapAreas[ idx ].numPages & UHEAP_ALLOCATED) == 0 ||
    (uheapAreas[ idx ].numPages & UHEAP_BUDDY) != 0 || uheapShareIDs[ idx ] == 0)
    panic("sfree: invalid address %x", addr);
  uint32 numPages = uheapAreas[ idx ].numPages & UHEAP_SIZE_MASK;
  if (sys_delete_shared_object(uheapShareIDs[ idx ], (void *)addr) < 0)
    panic("sfree: can't free the shared object at address %x", addr);

  uheapShareIDs[ idx ] = 0;
  uheapAreas[ idx ].numPages = 0;
  uheap_add_free_area(idx, numPages);
}
