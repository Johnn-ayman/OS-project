/*
 * dynamic_allocator.c
 *
 *  Created on: Sep 21, 2023
 *      Author: HP
 */
#include <inc/assert.h>
#include <inc/string.h>
#include "../inc/dynamic_allocator.h"

/************************************************************************************/
//==================================================================================//
//============================== GIVEN FUNCTIONS ===================================//
//==================================================================================//
// TODO: [PROJECT'26.GM#1] DYNAMIC ALLOCATOR - [0] GIVEN FUNCTIONS
//==================================
// [1] INITIALIZE BUDDY FREE LISTS:
//==================================
void buddy_init()
{
  // panic("buddy_init is not implemented yet");

  for (int l = BUDDY_LOWER_LEVEL; l <= BUDDY_UPPER_LEVEL; ++l)
  {
    LIST_INIT(&(freeBlockLists[l]));
  }
}
//====================================
// [2] PRINT SIZE OF FREE LISTS:
//====================================
void PrintFreeBlockLists()
{
  for (int i = BUDDY_LOWER_LEVEL; i <= BUDDY_UPPER_LEVEL; ++i)
  {
    cprintf("Level#%d: %d\n", i, LIST_SIZE(&freeBlockLists[i]));
  }
}
/************************************************************************************/

//==================================================================================//
//============================ REQUIRED FUNCTIONS ==================================//
//==================================================================================//
//===========================
// [1] GET BLOCK SIZE:
//===========================
__inline__ uint32 get_block_size(void *va)
{
  // TODO: [PROJECT'26.GM#1] DYNAMIC ALLOCATOR - [1] get_block_size
  // Your code is here
  // Comment the following line
  // panic("get_block_size() not implemented");

  if (va == NULL)
    return 0;
  struct BlockMetaData *szDynBlk = (struct BlockMetaData *)((uint32)va - META_DATA_SIZE);
  return BLOCK_SIZE(szDynBlk->level);
}
//===========================
// [2] ALLOCATE BLOCK:
//===========================
void *alloc_block(uint32 requiredSize)
{
  // TODO: [PROJECT'26.GM#1] DYNAMIC ALLOCATOR - [2] alloc_block
  // Your code is here
  // Comment the following line
  // panic("alloc_block() not implemented");

  if (requiredSize == 0 || requiredSize > DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE)
    return NULL;
  int reqDynLvl = BUDDY_LOWER_LEVEL;
  while (BLOCK_SIZE(reqDynLvl) < requiredSize + META_DATA_SIZE)
    reqDynLvl++;
  int freeDynLvlIt = reqDynLvl;
  while (freeDynLvlIt <= BUDDY_UPPER_LEVEL && LIST_EMPTY(&freeBlockLists[freeDynLvlIt]))
    freeDynLvlIt++;

  if (freeDynLvlIt > BUDDY_UPPER_LEVEL)
  {
    void *newDynPg = create_buddy_space();
    if (newDynPg == NULL)
      return NULL;
    struct BlockMetaData *lftDynHalf = (struct BlockMetaData *)newDynPg;
    struct BlockMetaData *rgtDynHalf = (struct BlockMetaData *)((uint32)newDynPg + BLOCK_SIZE(BUDDY_UPPER_LEVEL));
    lftDynHalf->level = BUDDY_UPPER_LEVEL;
    lftDynHalf->is_free = 1;
    rgtDynHalf->level = BUDDY_UPPER_LEVEL;
    rgtDynHalf->is_free = 1;
    LIST_INSERT_TAIL(&freeBlockLists[BUDDY_UPPER_LEVEL], lftDynHalf);
    LIST_INSERT_TAIL(&freeBlockLists[BUDDY_UPPER_LEVEL], rgtDynHalf);
    freeDynLvlIt = BUDDY_UPPER_LEVEL;
  }
  struct BlockMetaData *pickDynBlk = LIST_FIRST(&freeBlockLists[freeDynLvlIt]);
  LIST_REMOVE(&freeBlockLists[freeDynLvlIt], pickDynBlk);
  while (freeDynLvlIt > reqDynLvl)
  {
    freeDynLvlIt--;
    struct BlockMetaData *splitDynBud = (struct BlockMetaData *)((uint32)pickDynBlk + BLOCK_SIZE(freeDynLvlIt));
    splitDynBud->level = freeDynLvlIt;
    splitDynBud->is_free = 1;
    LIST_INSERT_TAIL(&freeBlockLists[freeDynLvlIt], splitDynBud);
  }

  pickDynBlk->level = reqDynLvl;
  pickDynBlk->is_free = 0;
  return (void *)((uint32)pickDynBlk + META_DATA_SIZE);
}

//===================================================
// [3] FREE BLOCK WITH COALESCING:
//===================================================
void free_block(void *va)
{
  // TODO: [PROJECT'26.GM#1] DYNAMIC ALLOCATOR - [3] free_block
  // Your code is here
  // Comment the following line
  // panic("free_block() not implemented");

  if (va == NULL)
    return;
  struct BlockMetaData *frDynBlk = (struct BlockMetaData *)((uint32)va - META_DATA_SIZE);
  if (frDynBlk->is_free)
    return;
  int mrgDynLvlIt = frDynBlk->level;

  while (1)
  {
    struct BlockMetaData *mrgDynBud = (struct BlockMetaData *)((uint32)frDynBlk ^ BLOCK_SIZE(mrgDynLvlIt));
    if (mrgDynBud->is_free == 0 || mrgDynBud->level != mrgDynLvlIt)
      break;
    LIST_REMOVE(&freeBlockLists[mrgDynLvlIt], mrgDynBud);
    if (mrgDynBud < frDynBlk)
      frDynBlk = mrgDynBud;
    if (mrgDynLvlIt == BUDDY_UPPER_LEVEL)
    {
      delete_buddy_space(frDynBlk);
      return;
    }
    mrgDynLvlIt++;
  }

  frDynBlk->level = mrgDynLvlIt;
  frDynBlk->is_free = 1;
  LIST_INSERT_TAIL(&freeBlockLists[mrgDynLvlIt], frDynBlk);
}

//=================================================================================//
//============================== BONUS FUNCTION ===================================//
//=================================================================================//

//===========================
// [1] REALLOCATE BLOCK:
//===========================
void *realloc_block(void *va, uint32 newSize)
{
  // TODO: [PROJECT'26.BONUS#1] KERNEL REALLOC - realloc_block
  // Your code is here
  // Comment the following line
  panic("realloc_block() Not implemented yet");
}
