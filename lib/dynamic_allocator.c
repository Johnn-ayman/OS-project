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
//TODO: [PROJECT'26.GM#1] DYNAMIC ALLOCATOR - [0] GIVEN FUNCTIONS
//==================================
// [1] INITIALIZE BUDDY FREE LISTS:
//==================================
void buddy_init()
{
	//panic("buddy_init is not implemented yet");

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
	//TODO: [PROJECT'26.GM#1] DYNAMIC ALLOCATOR - [1] get_block_size
	//Your code is here
	//Comment the following line
	//panic("get_block_size() not implemented");

    if( va == NULL )
        return 0;
    struct BlockMetaData* szBlk_ha = (struct BlockMetaData*)((uint32)va - META_DATA_SIZE);
    return BLOCK_SIZE( szBlk_ha->level );
}
//===========================
// [2] ALLOCATE BLOCK:
//===========================
void *alloc_block(uint32 requiredSize)
{
	//TODO: [PROJECT'26.GM#1] DYNAMIC ALLOCATOR - [2] alloc_block
	//Your code is here
	//Comment the following line
	//panic("alloc_block() not implemented");

    if( requiredSize == 0 || requiredSize > DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE )
        return NULL;
    int reqLvl_ha = BUDDY_LOWER_LEVEL;
    while( BLOCK_SIZE( reqLvl_ha ) < requiredSize + META_DATA_SIZE )
        reqLvl_ha++;
    int freeLvlIt_ha = reqLvl_ha;
    while( freeLvlIt_ha <= BUDDY_UPPER_LEVEL && LIST_EMPTY( &freeBlockLists[freeLvlIt_ha] ) )
        freeLvlIt_ha++;

    if( freeLvlIt_ha > BUDDY_UPPER_LEVEL )
    {
        void* newPg_ha = create_buddy_space();
        if( newPg_ha == NULL )
            return NULL;
        struct BlockMetaData* lftHalf_ha = (struct BlockMetaData*)newPg_ha;
        struct BlockMetaData* rgtHalf_ha = (struct BlockMetaData*)((uint32)newPg_ha + BLOCK_SIZE( BUDDY_UPPER_LEVEL ));
        lftHalf_ha->level = BUDDY_UPPER_LEVEL;
        lftHalf_ha->is_free = 1;
        rgtHalf_ha->level = BUDDY_UPPER_LEVEL;
        rgtHalf_ha->is_free = 1;
        LIST_INSERT_TAIL( &freeBlockLists[BUDDY_UPPER_LEVEL], lftHalf_ha );
        LIST_INSERT_TAIL( &freeBlockLists[BUDDY_UPPER_LEVEL], rgtHalf_ha );
        freeLvlIt_ha = BUDDY_UPPER_LEVEL;
    }
    struct BlockMetaData* pickBlk_ha = LIST_FIRST( &freeBlockLists[freeLvlIt_ha] );
    LIST_REMOVE( &freeBlockLists[freeLvlIt_ha], pickBlk_ha );
    while( freeLvlIt_ha > reqLvl_ha )
    {
        freeLvlIt_ha--;
        struct BlockMetaData* splitBud_ha = (struct BlockMetaData*)((uint32)pickBlk_ha + BLOCK_SIZE( freeLvlIt_ha ));
        splitBud_ha->level = freeLvlIt_ha;
        splitBud_ha->is_free = 1;
        LIST_INSERT_TAIL( &freeBlockLists[freeLvlIt_ha], splitBud_ha );
    }

    pickBlk_ha->level = reqLvl_ha;
    pickBlk_ha->is_free = 0;
    return (void *)((uint32)pickBlk_ha + META_DATA_SIZE);
}

//===================================================
// [3] FREE BLOCK WITH COALESCING:
//===================================================
void free_block(void *va)
{
	//TODO: [PROJECT'26.GM#1] DYNAMIC ALLOCATOR - [3] free_block
	//Your code is here
	//Comment the following line
	//panic("free_block() not implemented");

    if( va == NULL )
        return;
    struct BlockMetaData* frBlk_ha = (struct BlockMetaData*)((uint32)va - META_DATA_SIZE);
    if( frBlk_ha->is_free )
        return;
    int mrgLvlIt_ha = frBlk_ha->level;

    while( 1 )
    {
        struct BlockMetaData* mrgBud_ha = (struct BlockMetaData*)((uint32)frBlk_ha ^ BLOCK_SIZE( mrgLvlIt_ha ));
        if( mrgBud_ha->is_free == 0 || mrgBud_ha->level != mrgLvlIt_ha )
            break;
        LIST_REMOVE( &freeBlockLists[mrgLvlIt_ha], mrgBud_ha );
        if( mrgBud_ha < frBlk_ha )
            frBlk_ha = mrgBud_ha;
        if( mrgLvlIt_ha == BUDDY_UPPER_LEVEL )
        {
            delete_buddy_space( frBlk_ha );
            return;
        }
        mrgLvlIt_ha++;
    }

    frBlk_ha->level = mrgLvlIt_ha;
    frBlk_ha->is_free = 1;
    LIST_INSERT_TAIL( &freeBlockLists[mrgLvlIt_ha], frBlk_ha );
}

//=================================================================================//
//============================== BONUS FUNCTION ===================================//
//=================================================================================//

//===========================
// [1] REALLOCATE BLOCK:
//===========================
void *realloc_block(void* va, uint32 newSize)
{
	//TODO: [PROJECT'26.BONUS#1] KERNEL REALLOC - realloc_block
	//Your code is here
	//Comment the following line
	//panic("realloc_block() Not implemented yet");

    if( va == NULL )
        return alloc_block( newSize );
    if( newSize == 0 )
    {
        free_block( va );
        return NULL;
    }
    if( newSize > DYN_ALLOC_MAX_BLOCK_SIZE - META_DATA_SIZE )
        return NULL;
    struct BlockMetaData* reBlk_haB = (struct BlockMetaData*)((uint32)va - META_DATA_SIZE);
    int curLvlIt_haB = reBlk_haB->level;

    int tgtLvl_haB = BUDDY_LOWER_LEVEL;
    while( BLOCK_SIZE( tgtLvl_haB ) < newSize + META_DATA_SIZE )
        tgtLvl_haB++;
    if( tgtLvl_haB == curLvlIt_haB )
        return va;
    if( tgtLvl_haB < curLvlIt_haB )
    {
        while( curLvlIt_haB > tgtLvl_haB )
        {
            curLvlIt_haB--;
            struct BlockMetaData* shrBud_haB = (struct BlockMetaData*)((uint32)reBlk_haB + BLOCK_SIZE( curLvlIt_haB ));
            shrBud_haB->level = curLvlIt_haB;
            shrBud_haB->is_free = 1;
            LIST_INSERT_TAIL( &freeBlockLists[curLvlIt_haB], shrBud_haB );
        }
        reBlk_haB->level = tgtLvl_haB;
        return va;
    }

    uint32 oldDataSz_haB = BLOCK_SIZE( curLvlIt_haB ) - META_DATA_SIZE;
    void* movedVA_haB = alloc_block( newSize );
    if( movedVA_haB == NULL )
        return NULL;
    memcpy( movedVA_haB, va, oldDataSz_haB );
    free_block( va );
    return movedVA_haB;
}
