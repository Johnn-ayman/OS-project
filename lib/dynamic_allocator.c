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
    struct BlockMetaData* blk = (struct BlockMetaData*)((uint32)va - META_DATA_SIZE);
    return BLOCK_SIZE( blk->level );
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
    int level = BUDDY_LOWER_LEVEL;
    while( BLOCK_SIZE( level ) < requiredSize + META_DATA_SIZE )
        level++;
    int i = level;
    while( i <= BUDDY_UPPER_LEVEL && LIST_EMPTY( &freeBlockLists[i] ) )
        i++;

    if( i > BUDDY_UPPER_LEVEL )
    {
        void* page = create_buddy_space();
        if( page == NULL )
            return NULL;
        struct BlockMetaData* left = (struct BlockMetaData*)page;
        struct BlockMetaData* right = (struct BlockMetaData*)((uint32)page + BLOCK_SIZE( BUDDY_UPPER_LEVEL ));
        left->level = BUDDY_UPPER_LEVEL;
        left->is_free = 1;
        right->level = BUDDY_UPPER_LEVEL;
        right->is_free = 1;
        LIST_INSERT_TAIL( &freeBlockLists[BUDDY_UPPER_LEVEL], left );
        LIST_INSERT_TAIL( &freeBlockLists[BUDDY_UPPER_LEVEL], right );
        i = BUDDY_UPPER_LEVEL;
    }
    struct BlockMetaData* blk = LIST_FIRST( &freeBlockLists[i] );
    LIST_REMOVE( &freeBlockLists[i], blk );
    while( i > level )
    {
        i--;
        struct BlockMetaData* rightBuddy = (struct BlockMetaData*)((uint32)blk + BLOCK_SIZE( i ));
        rightBuddy->level = i;
        rightBuddy->is_free = 1;
        LIST_INSERT_TAIL( &freeBlockLists[i], rightBuddy );
    }

    blk->level = level;
    blk->is_free = 0;
    return (void *)((uint32)blk + META_DATA_SIZE);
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
    struct BlockMetaData* blk = (struct BlockMetaData*)((uint32)va - META_DATA_SIZE);
    if( blk->is_free )
        return;
    int level = blk->level;

    while( 1 )
    {
        struct BlockMetaData* buddy = (struct BlockMetaData*)((uint32)blk ^ BLOCK_SIZE( level ));
        if( buddy->is_free == 0 || buddy->level != level )
            break;
        LIST_REMOVE( &freeBlockLists[level], buddy );
        if( buddy < blk )
            blk = buddy;
        if( level == BUDDY_UPPER_LEVEL )
        {
            delete_buddy_space( blk );
            return;
        }
        level++;
    }

    blk->level = level;
    blk->is_free = 1;
    LIST_INSERT_TAIL( &freeBlockLists[level], blk );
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
    struct BlockMetaData* blk = (struct BlockMetaData*)((uint32)va - META_DATA_SIZE);
    int level = blk->level;

    int newLevel = BUDDY_LOWER_LEVEL;
    while( BLOCK_SIZE( newLevel ) < newSize + META_DATA_SIZE )
        newLevel++;
    if( newLevel == level )
        return va;
    if( newLevel < level )
    {
        while( level > newLevel )
        {
            level--;
            struct BlockMetaData* rightBuddy = (struct BlockMetaData*)((uint32)blk + BLOCK_SIZE( level ));
            rightBuddy->level = level;
            rightBuddy->is_free = 1;
            LIST_INSERT_TAIL( &freeBlockLists[level], rightBuddy );
        }
        blk->level = newLevel;
        return va;
    }

    uint32 oldSize = BLOCK_SIZE( level ) - META_DATA_SIZE;
    void* newVA = alloc_block( newSize );
    if( newVA == NULL )
        return NULL;
    memcpy( newVA, va, oldSize );
    free_block( va );
    return newVA;
}
