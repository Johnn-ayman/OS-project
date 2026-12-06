#include <inc/lib.h>

/************************************************************************************/
//==================================================================================//
//============================== GIVEN FUNCTIONS ===================================//
//==================================================================================//
// TODO: [PROJECT'26.IM#2] USER HEAP - [0] GIVEN FUNCTION
int __firstTimeFlag = 1;
void uheap_init()
{
  if (__firstTimeFlag)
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

#define UH_USH_TAKEN 0x80000000
#define UH_USH_BUDDY 0x40000000
#define UH_USH_LEN_MASK 0x3FFFFFFF

struct freeUshHole
{
  uint32 holeUshPgs;
  LIST_ENTRY(freeUshHole)
  prev_next_info;
};
LIST_HEAD(FreeUshHole_lst, freeUshHole);

static struct FreeUshHole_lst freeUshHoles;
static struct freeUshHole holeUshNods[NUM_OF_UHEAP_PAGES];

static void putUshHole(uint32 putUshIdx, uint32 putUshPgs)
{
  struct freeUshHole *befUshHole = NULL;
  struct freeUshHole *aftUshHoleIt = LIST_FIRST(&freeUshHoles);
  while (aftUshHoleIt != NULL && (uint32)(aftUshHoleIt - holeUshNods) < putUshIdx)
  {
    befUshHole = aftUshHoleIt;
    aftUshHoleIt = LIST_NEXT(aftUshHoleIt);
  }

  uint32 joinUshIdx = putUshIdx;
  uint32 joinUshPgs = putUshPgs;
  struct freeUshHole *anchorUshHole = befUshHole;
  if (befUshHole != NULL && (uint32)(befUshHole - holeUshNods) + befUshHole->holeUshPgs == joinUshIdx)
  {
    joinUshIdx = (uint32)(befUshHole - holeUshNods);
    joinUshPgs += befUshHole->holeUshPgs;
    anchorUshHole = LIST_PREV(befUshHole);
    LIST_REMOVE(&freeUshHoles, befUshHole);
  }
  if (aftUshHoleIt != NULL && joinUshIdx + joinUshPgs == (uint32)(aftUshHoleIt - holeUshNods))
  {
    joinUshPgs += aftUshHoleIt->holeUshPgs;
    LIST_REMOVE(&freeUshHoles, aftUshHoleIt);
  }

  if (USER_HEAP_START + (joinUshIdx + joinUshPgs) * PAGE_SIZE == uheapPageAllocBreak)
  {
    uheapPageAllocBreak = USER_HEAP_START + joinUshIdx * PAGE_SIZE;
    return;
  }

  struct freeUshHole *madeUshHole = &holeUshNods[joinUshIdx];
  madeUshHole->holeUshPgs = joinUshPgs;
  if (anchorUshHole == NULL)
  {
    LIST_INSERT_HEAD(&freeUshHoles, madeUshHole);
  }
  else
  {
    LIST_INSERT_AFTER(&freeUshHoles, anchorUshHole, madeUshHole);
  }
}

static void *takeUshPages(uint32 takeUshPgs)
{
  struct freeUshHole *scanUshHoleIt;
  struct freeUshHole *fitUshHole = NULL;
  struct freeUshHole *bigUshHole = NULL;
  uint32 takeUshIdx;

  for (scanUshHoleIt = LIST_FIRST(&freeUshHoles); scanUshHoleIt != NULL; scanUshHoleIt = LIST_NEXT(scanUshHoleIt))
  {
    if (scanUshHoleIt->holeUshPgs == takeUshPgs)
    {
      fitUshHole = scanUshHoleIt;
      break;
    }
    if (scanUshHoleIt->holeUshPgs > takeUshPgs && (bigUshHole == NULL || scanUshHoleIt->holeUshPgs > bigUshHole->holeUshPgs))
    {
      bigUshHole = scanUshHoleIt;
    }
  }
  if (fitUshHole == NULL)
    fitUshHole = bigUshHole;

  if (fitUshHole != NULL)
  {
    takeUshIdx = (uint32)(fitUshHole - holeUshNods);
    uint32 leftUshPgs = fitUshHole->holeUshPgs - takeUshPgs;
    struct freeUshHole *prevUshHole = LIST_PREV(fitUshHole);
    LIST_REMOVE(&freeUshHoles, fitUshHole);
    if (leftUshPgs > 0)
    {
      struct freeUshHole *tailUshHole = &holeUshNods[takeUshIdx + takeUshPgs];
      tailUshHole->holeUshPgs = leftUshPgs;
      if (prevUshHole == NULL)
      {
        LIST_INSERT_HEAD(&freeUshHoles, tailUshHole);
      }
      else
      {
        LIST_INSERT_AFTER(&freeUshHoles, prevUshHole, tailUshHole);
      }
    }
  }
  else
  {
    uint32 roomUshPgs = (USER_HEAP_MAX - uheapPageAllocBreak) / PAGE_SIZE;
    if (takeUshPgs > roomUshPgs)
      return NULL;
    takeUshIdx = (uheapPageAllocBreak - USER_HEAP_START) / PAGE_SIZE;
    uheapPageAllocBreak += takeUshPgs * PAGE_SIZE;
  }

  holeUshNods[takeUshIdx].holeUshPgs = takeUshPgs | UH_USH_TAKEN;

  return (void *)(USER_HEAP_START + takeUshIdx * PAGE_SIZE);
}

/**************************************************/
/* BLOCK ALLOCATOR */
/**************************************************/
//=================================
// [1] CREATE NEW BUDDY SPACE:
//=================================
void *create_buddy_space()
{
  // TODO: [PROJECT'26.IM#2] USER HEAP - [1] create_buddy_space
  // Your code is here
  // Comment the following line
  // panic("create_buddy_space() is not implemented yet...!!");

  void *budUshPgVA = takeUshPages(1);
  if (budUshPgVA == NULL)
    return NULL;
  holeUshNods[((uint32)budUshPgVA - USER_HEAP_START) / PAGE_SIZE].holeUshPgs |= UH_USH_BUDDY;

  sys_allocate_user_mem((uint32)budUshPgVA, PAGE_SIZE);

  return budUshPgVA;
}
//=================================
// [2] DELETE EXISTING BUDDY SPACE:
//=================================
void delete_buddy_space(void *va)
{
  // TODO: [PROJECT'26.IM#2] USER HEAP - [2] delete_buddy_space
  // Your code is here
  // Comment the following line
  // panic("delete_buddy_space() is not implemented yet...!!");

  uint32 budUshAddr = (uint32)va;
  if (budUshAddr < uheapPageAllocStart || budUshAddr >= uheapPageAllocBreak || (budUshAddr & (PAGE_SIZE - 1)) != 0)
    panic("delete_buddy_space: invalid buddy page address %x", budUshAddr);

  uint32 budUshIdx = (budUshAddr - USER_HEAP_START) / PAGE_SIZE;
  if ((holeUshNods[budUshIdx].holeUshPgs & UH_USH_BUDDY) == 0)
    panic("delete_buddy_space: the page at address %x is not a buddy page", budUshAddr);

  sys_free_user_mem(budUshAddr, PAGE_SIZE);
  holeUshNods[budUshIdx].holeUshPgs = 0;
  putUshHole(budUshIdx, 1);
}

/**************************************************/
/* PAGE ALLOCATOR */
/**************************************************/
//=================================
// [3] ALLOCATE SPACE IN USER HEAP:
//=================================

void *malloc(uint32 size)
{
  //==============================================================
  // DON'T CHANGE THIS CODE========================================
  uheap_init();
  if (size == 0)
    return NULL;
  //==============================================================
  // TODO: [PROJECT'26.IM#2] USER HEAP - [3] malloc
  // Your code is here
  // Comment the following line
  // panic("malloc() is not implemented yet...!!");

  if (size <= DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE)
  {
    return alloc_block(size);
  }
  if (size > USER_HEAP_MAX - USER_HEAP_START)
    return NULL;

  uint32 mlcUshPgs = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  void *mlcUshVA = takeUshPages(mlcUshPgs);
  if (mlcUshVA == NULL)
    return NULL;

  sys_allocate_user_mem((uint32)mlcUshVA, mlcUshPgs * PAGE_SIZE);

  return mlcUshVA;
}

//=================================
// [4] FREE SPACE FROM USER HEAP:
//=================================
void free(void *virtual_address)
{
  // TODO: [PROJECT'26.IM#2] USER HEAP - [5] free
  // Your code is here
  // Comment the following line
  // panic("free() is not implemented yet...!!");

  uint32 frUshAddr = (uint32)virtual_address;
  if (frUshAddr < uheapPageAllocStart || frUshAddr >= uheapPageAllocBreak)
    panic("free: invalid address %x", frUshAddr);

  uint32 frUshIdx = (frUshAddr - USER_HEAP_START) / PAGE_SIZE;
  if (holeUshNods[frUshIdx].holeUshPgs & UH_USH_BUDDY)
  {
    if ((frUshAddr & (PAGE_SIZE - 1)) < META_DATA_SIZE)
      panic("free: invalid address %x", frUshAddr);
    free_block(virtual_address);
  }
  else
  {
    if ((frUshAddr & (PAGE_SIZE - 1)) != 0 || (holeUshNods[frUshIdx].holeUshPgs & UH_USH_TAKEN) == 0)
      panic("free: invalid address %x", frUshAddr);
    uint32 frUshPgs = holeUshNods[frUshIdx].holeUshPgs & UH_USH_LEN_MASK;
    holeUshNods[frUshIdx].holeUshPgs = 0;
    putUshHole(frUshIdx, frUshPgs);

    sys_free_user_mem(frUshAddr, frUshPgs * PAGE_SIZE);
  }
}

static int32 shrUshIds[NUM_OF_UHEAP_PAGES];

//=================================
// [5] ALLOCATE SHARED VARIABLE:
//=================================
void *smalloc(char *sharedVarName, uint32 size, uint8 isWritable)
{
  //==============================================================
  // DON'T CHANGE THIS CODE========================================
  uheap_init();
  if (size == 0)
    return NULL;
  //==============================================================

  // TODO: [PROJECT'26.IM#6] SHARED MEMORY - [3] smalloc
  // Your code is here
  // Comment the following line
  // panic("smalloc() is not implemented yet...!!");

  if (size > USER_HEAP_MAX - USER_HEAP_START)
    return NULL;
  uint32 smUshPgs = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  void *smUshVA = takeUshPages(smUshPgs);
  if (smUshVA == NULL)
    return NULL;

  int smUshShrId = sys_create_shared_object(sharedVarName, size, isWritable, smUshVA);
  if (smUshShrId < 0)
  {
    uint32 smUshUndoIdx = ((uint32)smUshVA - USER_HEAP_START) / PAGE_SIZE;
    holeUshNods[smUshUndoIdx].holeUshPgs = 0;
    putUshHole(smUshUndoIdx, smUshPgs);
    return NULL;
  }

  shrUshIds[((uint32)smUshVA - USER_HEAP_START) / PAGE_SIZE] = smUshShrId;

  return smUshVA;
}

//========================================
// [6] SHARE ON ALLOCATED SHARED VARIABLE:
//========================================
void *sget(int32 ownerEnvID, char *sharedVarName)
{
  //==============================================================
  // DON'T CHANGE THIS CODE========================================
  uheap_init();
  //==============================================================

  // TODO: [PROJECT'26.IM#6] SHARED MEMORY - [5] sget
  // Your code is here
  // Comment the following line
  // panic("sget() is not implemented yet...!!");

  int sgUshSz = 0;
  int sgUshShrId = sys_get_share_info(ownerEnvID, sharedVarName, &sgUshSz);
  if (sgUshShrId < 0 || sgUshSz <= 0)
    return NULL;
  uint32 sgUshPgs = ROUNDUP((uint32)sgUshSz, PAGE_SIZE) / PAGE_SIZE;
  void *sgUshVA = takeUshPages(sgUshPgs);
  if (sgUshVA == NULL)
    return NULL;

  if (sys_get_shared_object(sgUshShrId, sgUshVA) < 0)
  {
    uint32 sgUshUndoIdx = ((uint32)sgUshVA - USER_HEAP_START) / PAGE_SIZE;
    holeUshNods[sgUshUndoIdx].holeUshPgs = 0;
    putUshHole(sgUshUndoIdx, sgUshPgs);
    return NULL;
  }

  shrUshIds[((uint32)sgUshVA - USER_HEAP_START) / PAGE_SIZE] = sgUshShrId;

  return sgUshVA;
}

//==================================================================================//
//============================== BONUS FUNCTIONS ===================================//
//==================================================================================//
//=================================
// FREE SHARED VARIABLE:
//=================================
void sfree(void *virtual_address)
{
  // TODO: [PROJECT'26.BONUS#4] EXIT #2 - [3] Free Shared Variables (sfree)
  // Your code is here
  // Comment the following line
  panic("sfree() is not implemented yet...!!");
}
