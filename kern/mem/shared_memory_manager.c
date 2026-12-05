#include <inc/memlayout.h>
#include "shared_memory_manager.h"

#include <inc/mmu.h>
#include <inc/error.h>
#include <inc/string.h>
#include <inc/assert.h>
#include <inc/queue.h>
#include <inc/syscall.h>
#include <inc/environment_definitions.h>
#include <kern/cpu/cpu.h>
#include <kern/proc/user_environment.h>
#include "kheap.h"
#include "memory_manager.h"

void free_share(struct Share* ptrShare);
struct Share* alloc_share(int32 ownerID, char* shareName, uint32 size, uint8 isWritable);

/************************************************************************************/
//==================================================================================//
//============================== GIVEN FUNCTIONS ===================================//
//==================================================================================//
//TODO: [PROJECT'26.IM#6] SHARED MEMORY - [0] GIVEN FUNCTIONS
//===========================
// [1] INITIALIZE SHARES:
//===========================
//Initialize the list and the corresponding lock
void sharing_init()
{
#if USE_KHEAP
	LIST_INIT(&AllShares.shares_list) ;
	init_kspinlock(&AllShares.shareslock, "shares lock");
	//init_sleeplock(&AllShares.sharessleeplock, "shares sleep lock");
#else
	panic("not handled when KERN HEAP is disabled");
#endif
}
//===========================
// [2] Allocate ShareHandle:
//===========================
//Allocate ShareHandle object from the local storage of the given env
//Return:
//	a) if found: new ShareHandle object
//	b) else: NULL
struct ShareHandle* allocate_share_handle(struct Env* e)
{
	struct ShareHandle* handle = LIST_FIRST(&(e->__fshl__));
	if (handle == NULL) return NULL;
	LIST_REMOVE(&(e->__fshl__), handle);
	return handle;
}
//===========================
// [3] Free ShareHandle:
//===========================
//Free ShareHandle object by adding it to the local storage of the given env
void free_share_handle(struct Env* e, struct ShareHandle* shareHandle)
{
	if (shareHandle == NULL) return ;
	memset(shareHandle, 0, sizeof(struct ShareHandle));
	LIST_INSERT_HEAD(&(e->__fshl__), shareHandle);
}
//=========================
// [4] Find Share Object:
//=========================
//Search for the given shared object in the "shareHandles" of the owner env
//Return:
//	a) if found: ID of the shared object
//	b) else: E_SHARED_MEM_NOT_EXISTS
int find_share(int32 ownerID, char* name)
{
#if USE_KHEAP
	struct Env* ownerEnv;
	envid2env(ownerID, &ownerEnv, 0);

	int ret = E_SHARED_MEM_NOT_EXISTS;
	struct ShareHandle* shrHandle = NULL;
	acquire_kspinlock(&(ownerEnv->shareHandles.handleslock));
	{
		LIST_FOREACH(shrHandle, &(ownerEnv->shareHandles.share_handles_list), ShareHandle)
		{
			//cprintf("shared var name = %s compared with %s\n", name, shr->name);
			if(strcmp(name, shrHandle->name)==0)
			{
				//cprintf("%s found\n", name);
				ret = shrHandle->ID;
				break;
			}
		}
	}
	release_kspinlock(&(ownerEnv->shareHandles.handleslock));
	return ret;
#else
	panic("not handled when KERN HEAP is disabled");
#endif
}
/************************************************************************************/


//==================================================================================//
//============================ REQUIRED FUNCTIONS ==================================//
//==================================================================================//


static int share_copy_name(const char * name, char * kname) {
  uint32 start = (uint32)name;
  if (name == NULL || CHECK_IF_KERNEL_ADDRESS(start))
    return -1;
  uint32 avail = USER_TOP - start;
  uint32 bound = (avail < NAMELEN) ? avail : NAMELEN;
  uint32 len = strnlen(name, bound);
  if (len == bound)
    return -1;
  strncpy(kname, name, len);
  kname[ len ] = '\0';

  return 0;
}

static struct Share * share_find_by_id(int32 id) {
  struct Share * share = NULL;
  LIST_FOREACH(share, &(AllShares.shares_list), Share) {
    if (share->ID == id)
      return share;
  }

  return NULL;
}

static int share_user_int_writable(struct Env * e, uint32 p) {
  const uint32 need = PERM_PRESENT | PERM_USER | PERM_WRITEABLE;
  if (p == 0 || p > USER_TOP - sizeof(int))
    return 0;
  for (uint32 va = ROUNDDOWN(p, PAGE_SIZE); va <= ROUNDDOWN(p + sizeof(int) - 1, PAGE_SIZE); va += PAGE_SIZE) {
    if ((e->env_page_directory[ PDX(va) ] & need) != need)
      return 0;
    int perm = pt_get_page_permissions(e->env_page_directory, va);
    if (perm == -1 || ((uint32)perm & need) != need)
      return 0;
  }

  return 1;
}

//=====================================
// [1] Alloc & Initialize Share Object:
//=====================================
//Allocates a new shared object and initialize its member
//It dynamically creates the "framesStorage"
//Return: allocatedObject (pointer to struct Share) passed by reference
struct Share* alloc_share(int32 ownerID, char* shareName, uint32 size, uint8 isWritable)
{
	//TODO: [PROJECT'26.IM#6] SHARED MEMORY - [1] alloc_share
	//Your code is here
	//Comment the following line
	//panic("alloc_share() is not implemented yet...!!");

  if (size == 0 || size > USER_HEAP_MAX - USER_HEAP_START || shareName == NULL)
    return NULL;
  uint32 numPages = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  struct Share * share = kmalloc(sizeof(struct Share));
  if (share == NULL)
    return NULL;
  struct FrameInfo ** frames = kmalloc(numPages * sizeof(struct FrameInfo *));
  if (frames == NULL) {
    kfree(share);
    return NULL;
  }
  memset(frames, 0, numPages * sizeof(struct FrameInfo *));

  memset(share, 0, sizeof(struct Share));
  share->ownerID = ownerID;
  strncpy(share->name, shareName, NAMELEN - 1);
  share->size = size;
  share->references = 1;
  share->isWritable = isWritable;
  share->framesStorage = frames;
  share->handle = NULL;
  share->ID = (int32)(((uint32)share) & 0x7FFFFFFF);

  return share;
}


//=========================
// [2] Create Share Object:
//=========================
int create_shared_object(int32 ownerID, char* shareName, uint32 size, uint8 isWritable, void* virtual_address)
{
	//TODO: [PROJECT'26.IM#6] SHARED MEMORY - [4] create_shared_object
	//Your code is here
	//Comment the following line
	//panic("create_shared_object() is not implemented yet...!!");

	struct Env* myenv = get_cpu_proc(); //The calling environment

  if (myenv == NULL || ownerID != myenv->env_id)
    return E_NO_SHARE;
  char kname[ NAMELEN ];
  if (share_copy_name(shareName, kname) < 0)
    return E_NO_SHARE;
  uint32 va = (uint32)virtual_address;
  if (size == 0 || size > USER_HEAP_MAX - USER_HEAP_START ||
    (va & (PAGE_SIZE - 1)) != 0 || va < USER_HEAP_START || va >= USER_HEAP_MAX)
    return E_NO_SHARE;
  uint32 numPages = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  if (numPages > (USER_HEAP_MAX - va) / PAGE_SIZE)
    return E_NO_SHARE;
  for (uint32 i = 0; i < numPages; i++) {
    uint32 pva = va + i * PAGE_SIZE;
    uint32 pde = myenv->env_page_directory[ PDX(pva) ];
    if (pde == 0)
      continue;
    if ((pde & PERM_PRESENT) == 0)
      return E_NO_SHARE;
    uint32 * ptr_table = NULL;
    if (get_frame_info(myenv->env_page_directory, pva, &ptr_table) != NULL)
      return E_NO_SHARE;
  }
  if (find_share(ownerID, kname) != E_SHARED_MEM_NOT_EXISTS)
    return E_SHARED_MEM_EXISTS;

  struct ShareHandle * handle = allocate_share_handle(myenv);
  if (handle == NULL)
    return E_NO_SHARE_HANDLE;
  struct Share * share = alloc_share(ownerID, kname, size, isWritable);
  if (share == NULL) {
    free_share_handle(myenv, handle);
    return E_NO_SHARE;
  }
  for (uint32 i = 0; i < numPages; i++) {
    uint32 pva = va + i * PAGE_SIZE;
    struct FrameInfo * frame = NULL;
    allocate_frame(&frame);
    map_frame(myenv->env_page_directory, frame, pva, PERM_USER | PERM_WRITEABLE | PERM_UHPAGE);
    memset((void *)pva, 0, PAGE_SIZE);
    share->framesStorage[ i ] = frame;
  }
  int32 shareID = share->ID;
  strcpy(handle->name, kname);
  handle->ID = shareID;
  share->handle = handle;
  acquire_kspinlock(&AllShares.shareslock);
  {
    LIST_INSERT_TAIL(&(AllShares.shares_list), share);
  }
  release_kspinlock(&AllShares.shareslock);
  acquire_kspinlock(&(myenv->shareHandles.handleslock));
  {
    LIST_INSERT_TAIL(&(myenv->shareHandles.share_handles_list), handle);
  }
  release_kspinlock(&(myenv->shareHandles.handleslock));

  return shareID;
}

//==============================
// [3] Get Info of Share Object:
//==============================
int get_share_info(int32 ownerID, char* shareName, int *size)
{
	//TODO: [PROJECT'26.IM#6] SHARED MEMORY - [2] get_share_info
	//Your code is here
	//Comment the following line
	//panic("get_share_info() is not implemented yet...!!");

  struct Env * myenv = get_cpu_proc();
  char kname[ NAMELEN ];
  if (myenv == NULL || share_copy_name(shareName, kname) < 0)
    return E_INVAL;
  if (!share_user_int_writable(myenv, (uint32)size))
    return E_INVAL;
  *size = 0;

  struct Env * ownerEnv = NULL;
  if (envid2env(ownerID, &ownerEnv, 0) != 0 || ownerEnv == NULL)
    return E_SHARED_MEM_NOT_EXISTS;
  int id = find_share(ownerID, kname);
  if (id < 0)
    return E_SHARED_MEM_NOT_EXISTS;
  int shareSize = 0;
  int found = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share * share = share_find_by_id(id);
    if (share != NULL) {
      shareSize = share->size;
      found = 1;
    }
  }
  release_kspinlock(&AllShares.shareslock);
  if (!found)
    return E_SHARED_MEM_NOT_EXISTS;

  *size = shareSize;

  return id;
}

//======================
// [4] Get Share Object:
//======================
int get_shared_object(int shareID, void* virtual_address)
{
	//TODO: [PROJECT'26.IM#6] SHARED MEMORY - [6] get_shared_object
	//Your code is here
	//Comment the following line
	//panic("get_shared_object() is not implemented yet...!!");

	struct Env* myenv = get_cpu_proc(); //The calling environment
  if (myenv == NULL)
    return E_SHARED_MEM_NOT_EXISTS;

  uint32 numPages = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share * share = share_find_by_id(shareID);
    if (share != NULL)
      numPages = ROUNDUP(share->size, PAGE_SIZE) / PAGE_SIZE;
  }
  release_kspinlock(&AllShares.shareslock);
  if (numPages == 0)
    return E_SHARED_MEM_NOT_EXISTS;
  uint32 va = (uint32)virtual_address;
  if ((va & (PAGE_SIZE - 1)) != 0 || va < USER_HEAP_START || va >= USER_HEAP_MAX ||
    numPages > (USER_HEAP_MAX - va) / PAGE_SIZE)
    return E_INVAL;
  for (uint32 i = 0; i < numPages; i++) {
    uint32 pva = va + i * PAGE_SIZE;
    uint32 pde = myenv->env_page_directory[ PDX(pva) ];
    if (pde == 0)
      continue;
    if ((pde & PERM_PRESENT) == 0)
      return E_INVAL;
    uint32 * ptr_table = NULL;
    if (get_frame_info(myenv->env_page_directory, pva, &ptr_table) != NULL)
      return E_INVAL;
  }

  struct FrameInfo ** frames = NULL;
  uint8 isWritable = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share * share = share_find_by_id(shareID);
    if (share != NULL && ROUNDUP(share->size, PAGE_SIZE) / PAGE_SIZE == numPages) {
      frames = share->framesStorage;
      isWritable = share->isWritable;
      share->references++;
    }
  }
  release_kspinlock(&AllShares.shareslock);
  if (frames == NULL)
    return E_SHARED_MEM_NOT_EXISTS;

  for (uint32 i = 0; i < numPages; i++) {
    map_frame(myenv->env_page_directory, frames[ i ], va + i * PAGE_SIZE,
        PERM_USER | (isWritable ? PERM_WRITEABLE : 0) | PERM_UHPAGE);
  }

  return 0;
}

//==================================================================================//
//============================== BONUS FUNCTIONS ===================================//
//==================================================================================//
//=========================
// [1] Delete Share Object:
//=========================
//delete the given shared object from the "shares_list"
//it should free its framesStorage and the share object itself
void free_share(struct Share* ptrShare)
{
	//TODO: [PROJECT'26.BONUS#4] EXIT #2 - [4] free_share
	//Your code is here
	//Comment the following line
	//panic("free_share() is not implemented yet...!!");

  if (ptrShare == NULL)
    return;
  acquire_kspinlock(&AllShares.shareslock);
  {
    if (share_find_by_id(ptrShare->ID) == ptrShare)
      LIST_REMOVE(&(AllShares.shares_list), ptrShare);
  }
  release_kspinlock(&AllShares.shareslock);

  struct Env * owner = NULL;
  struct ShareHandle * handle = ptrShare->handle;
  if (handle != NULL && envid2env(ptrShare->ownerID, &owner, 0) == 0 && owner != NULL) {
    acquire_kspinlock(&(owner->shareHandles.handleslock));
    {
      struct ShareHandle * h = NULL;
      LIST_FOREACH(h, &(owner->shareHandles.share_handles_list), ShareHandle) {
        if (h == handle && h->ID == ptrShare->ID) {
          LIST_REMOVE(&(owner->shareHandles.share_handles_list), h);
          free_share_handle(owner, h);
          break;
        }
      }
    }
    release_kspinlock(&(owner->shareHandles.handleslock));
  }

  kfree(ptrShare->framesStorage);
  kfree(ptrShare);
}

//=========================
// [2] Free Share Object:
//=========================
int delete_shared_object(struct Env* e, int shareID, void *startVA)
{
	//TODO: [PROJECT'26.BONUS#4] EXIT #2 - [5] delete_shared_object
	//Your code is here
	//Comment the following line
	//panic("delete_shared_object() is not implemented yet...!!");

  if (e == NULL)
    return E_INVAL;
  uint32 va = (uint32)startVA;
  if ((va & (PAGE_SIZE - 1)) != 0 || va < USER_HEAP_START || va >= USER_HEAP_MAX)
    return E_INVAL;
  struct Share * share = NULL;
  uint32 numPages = 0;
  int ret = 0;
  int isLast = 0;

  acquire_kspinlock(&AllShares.shareslock);
  {
    share = share_find_by_id(shareID);
    if (share == NULL) {
      ret = E_SHARED_MEM_NOT_EXISTS;
    } else {
      numPages = ROUNDUP(share->size, PAGE_SIZE) / PAGE_SIZE;
      if (numPages > (USER_HEAP_MAX - va) / PAGE_SIZE)
        ret = E_INVAL;
      for (uint32 i = 0; ret == 0 && i < numPages; i++) {
        uint32 pva = va + i * PAGE_SIZE;
        uint32 * ptr_table = NULL;
        if ((e->env_page_directory[ PDX(pva) ] & PERM_PRESENT) == 0 ||
          get_frame_info(e->env_page_directory, pva, &ptr_table) != share->framesStorage[ i ])
          ret = E_INVAL;
      }
      if (ret == 0) {
        share->references--;
        if (share->references == 0) {
          LIST_REMOVE(&(AllShares.shares_list), share);
          isLast = 1;
        }
      }
    }
  }
  release_kspinlock(&AllShares.shareslock);
  if (ret < 0)
    return ret;
  for (uint32 i = 0; i < numPages; i++) {
    uint32 pva = va + i * PAGE_SIZE;
    unmap_frame(e->env_page_directory, pva);
    pt_set_page_permissions(e->env_page_directory, pva, 0, PERM_UHPAGE);
  }

  if (isLast)
    free_share(share);

  return 0;
}
