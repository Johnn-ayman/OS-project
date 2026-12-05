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

#define UH_TAKEN_MEDHAT 0x80000000
#define UH_BUDDY_MEDHAT 0x40000000
#define UH_LEN_MASK_MEDHAT 0x3FFFFFFF

struct UhHole_medhat {
  uint32 holePgs_medhat;
  LIST_ENTRY(UhHole_medhat) prev_next_info;
};
LIST_HEAD(UhHoleList_medhat, UhHole_medhat);

static struct UhHoleList_medhat gs_uhHoles_medhat;
static struct UhHole_medhat gs_uhNodes_medhat[ NUM_OF_UHEAP_PAGES ];

static void uhPutHole_medhat(uint32 putIdx_medhat, uint32 putPgs_medhat) {
  struct UhHole_medhat * befHole_medhat = NULL;
  struct UhHole_medhat * aftHoleIt_medhat = LIST_FIRST(&gs_uhHoles_medhat);
  while (aftHoleIt_medhat != NULL && (uint32)(aftHoleIt_medhat - gs_uhNodes_medhat) < putIdx_medhat) {
    befHole_medhat = aftHoleIt_medhat;
    aftHoleIt_medhat = LIST_NEXT(aftHoleIt_medhat);
  }

  uint32 joinIdx_medhat = putIdx_medhat;
  uint32 joinPgs_medhat = putPgs_medhat;
  struct UhHole_medhat * anchorHole_medhat = befHole_medhat;
  if (befHole_medhat != NULL && (uint32)(befHole_medhat - gs_uhNodes_medhat) + befHole_medhat->holePgs_medhat == joinIdx_medhat) {
    joinIdx_medhat = (uint32)(befHole_medhat - gs_uhNodes_medhat);
    joinPgs_medhat += befHole_medhat->holePgs_medhat;
    anchorHole_medhat = LIST_PREV(befHole_medhat);
    LIST_REMOVE(&gs_uhHoles_medhat, befHole_medhat);
  }
  if (aftHoleIt_medhat != NULL && joinIdx_medhat + joinPgs_medhat == (uint32)(aftHoleIt_medhat - gs_uhNodes_medhat)) {
    joinPgs_medhat += aftHoleIt_medhat->holePgs_medhat;
    LIST_REMOVE(&gs_uhHoles_medhat, aftHoleIt_medhat);
  }

  if (USER_HEAP_START + (joinIdx_medhat + joinPgs_medhat) * PAGE_SIZE == uheapPageAllocBreak) {
    uheapPageAllocBreak = USER_HEAP_START + joinIdx_medhat * PAGE_SIZE;
    return;
  }

  struct UhHole_medhat * madeHole_medhat = &gs_uhNodes_medhat[ joinIdx_medhat ];
  madeHole_medhat->holePgs_medhat = joinPgs_medhat;
  if (anchorHole_medhat == NULL) {
    LIST_INSERT_HEAD(&gs_uhHoles_medhat, madeHole_medhat);
  } else {
    LIST_INSERT_AFTER(&gs_uhHoles_medhat, anchorHole_medhat, madeHole_medhat);
  }
}

static void * uhTakePages_medhat(uint32 takePgs_medhat) {
  struct UhHole_medhat * scanHoleIt_medhat;
  struct UhHole_medhat * fitHole_medhat = NULL;
  struct UhHole_medhat * bigHole_medhat = NULL;
  uint32 takeIdx_medhat;

  for (scanHoleIt_medhat = LIST_FIRST(&gs_uhHoles_medhat); scanHoleIt_medhat != NULL; scanHoleIt_medhat = LIST_NEXT(scanHoleIt_medhat)) {
    if (scanHoleIt_medhat->holePgs_medhat == takePgs_medhat) {
      fitHole_medhat = scanHoleIt_medhat;
      break;
    }
    if (scanHoleIt_medhat->holePgs_medhat > takePgs_medhat && (bigHole_medhat == NULL || scanHoleIt_medhat->holePgs_medhat > bigHole_medhat->holePgs_medhat)) {
      bigHole_medhat = scanHoleIt_medhat;
    }
  }
  if (fitHole_medhat == NULL)
    fitHole_medhat = bigHole_medhat;

  if (fitHole_medhat != NULL) {
    takeIdx_medhat = (uint32)(fitHole_medhat - gs_uhNodes_medhat);
    uint32 leftPgs_medhat = fitHole_medhat->holePgs_medhat - takePgs_medhat;
    struct UhHole_medhat * prevHole_medhat = LIST_PREV(fitHole_medhat);
    LIST_REMOVE(&gs_uhHoles_medhat, fitHole_medhat);
    if (leftPgs_medhat > 0) {
      struct UhHole_medhat * tailHole_medhat = &gs_uhNodes_medhat[ takeIdx_medhat + takePgs_medhat ];
      tailHole_medhat->holePgs_medhat = leftPgs_medhat;
      if (prevHole_medhat == NULL) {
        LIST_INSERT_HEAD(&gs_uhHoles_medhat, tailHole_medhat);
      } else {
        LIST_INSERT_AFTER(&gs_uhHoles_medhat, prevHole_medhat, tailHole_medhat);
      }
    }
  } else {
    uint32 roomPgs_medhat = (USER_HEAP_MAX - uheapPageAllocBreak) / PAGE_SIZE;
    if (takePgs_medhat > roomPgs_medhat)
      return NULL;
    takeIdx_medhat = (uheapPageAllocBreak - USER_HEAP_START) / PAGE_SIZE;
    uheapPageAllocBreak += takePgs_medhat * PAGE_SIZE;
  }

  gs_uhNodes_medhat[ takeIdx_medhat ].holePgs_medhat = takePgs_medhat | UH_TAKEN_MEDHAT;

  return (void *)(USER_HEAP_START + takeIdx_medhat * PAGE_SIZE);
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

  void * budPgVA_medhat = uhTakePages_medhat(1);
  if (budPgVA_medhat == NULL)
    return NULL;
  gs_uhNodes_medhat[ ((uint32)budPgVA_medhat - USER_HEAP_START) / PAGE_SIZE ].holePgs_medhat |= UH_BUDDY_MEDHAT;

  sys_allocate_user_mem((uint32)budPgVA_medhat, PAGE_SIZE);

  return budPgVA_medhat;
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

  uint32 budAddr_medhat = (uint32)va;
  if (budAddr_medhat < uheapPageAllocStart || budAddr_medhat >= uheapPageAllocBreak || (budAddr_medhat & (PAGE_SIZE - 1)) != 0)
    panic("delete_buddy_space: invalid buddy page address %x", budAddr_medhat);

  uint32 budIdx_medhat = (budAddr_medhat - USER_HEAP_START) / PAGE_SIZE;
  if ((gs_uhNodes_medhat[ budIdx_medhat ].holePgs_medhat & UH_BUDDY_MEDHAT) == 0)
    panic("delete_buddy_space: the page at address %x is not a buddy page", budAddr_medhat);

  sys_free_user_mem(budAddr_medhat, PAGE_SIZE);
  gs_uhNodes_medhat[ budIdx_medhat ].holePgs_medhat = 0;
  uhPutHole_medhat(budIdx_medhat, 1);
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

  uint32 mlcPgs_medhat = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  void * mlcVA_medhat = uhTakePages_medhat(mlcPgs_medhat);
  if (mlcVA_medhat == NULL)
    return NULL;

  sys_allocate_user_mem((uint32)mlcVA_medhat, mlcPgs_medhat * PAGE_SIZE);

  return mlcVA_medhat;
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

  uint32 frAddr_medhat = (uint32)virtual_address;
  if (frAddr_medhat < uheapPageAllocStart || frAddr_medhat >= uheapPageAllocBreak)
    panic("free: invalid address %x", frAddr_medhat);

  uint32 frIdx_medhat = (frAddr_medhat - USER_HEAP_START) / PAGE_SIZE;
  if (gs_uhNodes_medhat[ frIdx_medhat ].holePgs_medhat & UH_BUDDY_MEDHAT) {
    if ((frAddr_medhat & (PAGE_SIZE - 1)) < META_DATA_SIZE)
      panic("free: invalid address %x", frAddr_medhat);
    free_block(virtual_address);
  } else {
    if ((frAddr_medhat & (PAGE_SIZE - 1)) != 0 || (gs_uhNodes_medhat[ frIdx_medhat ].holePgs_medhat & UH_TAKEN_MEDHAT) == 0)
      panic("free: invalid address %x", frAddr_medhat);
    uint32 frPgs_medhat = gs_uhNodes_medhat[ frIdx_medhat ].holePgs_medhat & UH_LEN_MASK_MEDHAT;
    gs_uhNodes_medhat[ frIdx_medhat ].holePgs_medhat = 0;
    uhPutHole_medhat(frIdx_medhat, frPgs_medhat);

    sys_free_user_mem(frAddr_medhat, frPgs_medhat * PAGE_SIZE);
  }
}

static int32 gs_uhShrIds_hind[ NUM_OF_UHEAP_PAGES ];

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
  uint32 smPgs_hind = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  void * smVA_hind = uhTakePages_medhat(smPgs_hind);
  if (smVA_hind == NULL)
    return NULL;

  int smShrId_hind = sys_create_shared_object(sharedVarName, size, isWritable, smVA_hind);
  if (smShrId_hind < 0) {
    uint32 smUndoIdx_hind = ((uint32)smVA_hind - USER_HEAP_START) / PAGE_SIZE;
    gs_uhNodes_medhat[ smUndoIdx_hind ].holePgs_medhat = 0;
    uhPutHole_medhat(smUndoIdx_hind, smPgs_hind);
    return NULL;
  }

  gs_uhShrIds_hind[ ((uint32)smVA_hind - USER_HEAP_START) / PAGE_SIZE ] = smShrId_hind;

  return smVA_hind;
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

  int sgSz_hind = 0;
  int sgShrId_hind = sys_get_share_info(ownerEnvID, sharedVarName, &sgSz_hind);
  if (sgShrId_hind < 0 || sgSz_hind <= 0)
    return NULL;
  uint32 sgPgs_hind = ROUNDUP((uint32)sgSz_hind, PAGE_SIZE) / PAGE_SIZE;
  void * sgVA_hind = uhTakePages_medhat(sgPgs_hind);
  if (sgVA_hind == NULL)
    return NULL;

  if (sys_get_shared_object(sgShrId_hind, sgVA_hind) < 0) {
    uint32 sgUndoIdx_hind = ((uint32)sgVA_hind - USER_HEAP_START) / PAGE_SIZE;
    gs_uhNodes_medhat[ sgUndoIdx_hind ].holePgs_medhat = 0;
    uhPutHole_medhat(sgUndoIdx_hind, sgPgs_hind);
    return NULL;
  }

  gs_uhShrIds_hind[ ((uint32)sgVA_hind - USER_HEAP_START) / PAGE_SIZE ] = sgShrId_hind;

  return sgVA_hind;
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

  uint32 sfAddr_hindB = (uint32)virtual_address;
  if (sfAddr_hindB < uheapPageAllocStart || sfAddr_hindB >= uheapPageAllocBreak)
    panic("sfree: invalid address %x", sfAddr_hindB);

  uint32 sfIdx_hindB = (sfAddr_hindB - USER_HEAP_START) / PAGE_SIZE;
  if ((sfAddr_hindB & (PAGE_SIZE - 1)) != 0 || (gs_uhNodes_medhat[ sfIdx_hindB ].holePgs_medhat & UH_TAKEN_MEDHAT) == 0 ||
    (gs_uhNodes_medhat[ sfIdx_hindB ].holePgs_medhat & UH_BUDDY_MEDHAT) != 0 || gs_uhShrIds_hind[ sfIdx_hindB ] == 0)
    panic("sfree: invalid address %x", sfAddr_hindB);
  uint32 sfPgs_hindB = gs_uhNodes_medhat[ sfIdx_hindB ].holePgs_medhat & UH_LEN_MASK_MEDHAT;
  if (sys_delete_shared_object(gs_uhShrIds_hind[ sfIdx_hindB ], (void *)sfAddr_hindB) < 0)
    panic("sfree: can't free the shared object at address %x", sfAddr_hindB);

  gs_uhShrIds_hind[ sfIdx_hindB ] = 0;
  gs_uhNodes_medhat[ sfIdx_hindB ].holePgs_medhat = 0;
  uhPutHole_medhat(sfIdx_hindB, sfPgs_hindB);
}
