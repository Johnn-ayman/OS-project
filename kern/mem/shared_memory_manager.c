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

void free_share(struct Share *ptrShare);
struct Share *alloc_share(int32 ownerID, char *shareName, uint32 size, uint8 isWritable);

/************************************************************************************/
//==================================================================================//
//============================== GIVEN FUNCTIONS ===================================//
//==================================================================================//
// TODO: [PROJECT'26.IM#6] SHARED MEMORY - [0] GIVEN FUNCTIONS
//===========================
// [1] INITIALIZE SHARES:
//===========================
// Initialize the list and the corresponding lock
void sharing_init()
{
#if USE_KHEAP
  LIST_INIT(&AllShares.shares_list);
  init_kspinlock(&AllShares.shareslock, "shares lock");
  // init_sleeplock(&AllShares.sharessleeplock, "shares sleep lock");
#else
  panic("not handled when KERN HEAP is disabled");
#endif
}
//===========================
// [2] Allocate ShareHandle:
//===========================
// Allocate ShareHandle object from the local storage of the given env
// Return:
//	a) if found: new ShareHandle object
//	b) else: NULL
struct ShareHandle *allocate_share_handle(struct Env *e)
{
  struct ShareHandle *handle = LIST_FIRST(&(e->__fshl__));
  if (handle == NULL)
    return NULL;
  LIST_REMOVE(&(e->__fshl__), handle);
  return handle;
}
//===========================
// [3] Free ShareHandle:
//===========================
// Free ShareHandle object by adding it to the local storage of the given env
void free_share_handle(struct Env *e, struct ShareHandle *shareHandle)
{
  if (shareHandle == NULL)
    return;
  memset(shareHandle, 0, sizeof(struct ShareHandle));
  LIST_INSERT_HEAD(&(e->__fshl__), shareHandle);
}
//=========================
// [4] Find Share Object:
//=========================
// Search for the given shared object in the "shareHandles" of the owner env
// Return:
//	a) if found: ID of the shared object
//	b) else: E_SHARED_MEM_NOT_EXISTS
int find_share(int32 ownerID, char *name)
{
#if USE_KHEAP
  struct Env *ownerEnv;
  envid2env(ownerID, &ownerEnv, 0);

  int ret = E_SHARED_MEM_NOT_EXISTS;
  struct ShareHandle *shrHandle = NULL;
  acquire_kspinlock(&(ownerEnv->shareHandles.handleslock));
  {
    LIST_FOREACH(shrHandle, &(ownerEnv->shareHandles.share_handles_list), ShareHandle)
    {
      // cprintf("shared var name = %s compared with %s\n", name, shr->name);
      if (strcmp(name, shrHandle->name) == 0)
      {
        // cprintf("%s found\n", name);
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

static int shrTakeName(const char *usrShrName, char *safeShrName)
{
  uint32 nameShrAddr = (uint32)usrShrName;
  if (usrShrName == NULL || CHECK_IF_KERNEL_ADDRESS(nameShrAddr))
    return -1;
  uint32 nameShrRoom = USER_TOP - nameShrAddr;
  uint32 nameShrCap = (nameShrRoom < NAMELEN) ? nameShrRoom : NAMELEN;
  uint32 nameShrLen = strnlen(usrShrName, nameShrCap);
  if (nameShrLen == nameShrCap)
    return -1;
  strncpy(safeShrName, usrShrName, nameShrLen);
  safeShrName[nameShrLen] = '\0';

  return 0;
}

static struct Share *shrById(int32 wantedShrId)
{
  struct Share *hitShrIt = NULL;
  LIST_FOREACH(hitShrIt, &(AllShares.shares_list), Share)
  {
    if (hitShrIt->ID == wantedShrId)
      return hitShrIt;
  }

  return NULL;
}

static int shrIntOk(struct Env *chkShrEnv, uint32 intShrAddr)
{
  const uint32 needShrPerm = PERM_PRESENT | PERM_USER | PERM_WRITEABLE;
  if (intShrAddr == 0 || intShrAddr > USER_TOP - sizeof(int))
    return 0;
  for (uint32 chkShrVAIt = ROUNDDOWN(intShrAddr, PAGE_SIZE); chkShrVAIt <= ROUNDDOWN(intShrAddr + sizeof(int) - 1, PAGE_SIZE); chkShrVAIt += PAGE_SIZE)
  {
    if ((chkShrEnv->env_page_directory[PDX(chkShrVAIt)] & needShrPerm) != needShrPerm)
      return 0;
    int chkShrPerm = pt_get_page_permissions(chkShrEnv->env_page_directory, chkShrVAIt);
    if (chkShrPerm == -1 || ((uint32)chkShrPerm & needShrPerm) != needShrPerm)
      return 0;
  }

  return 1;
}

//=====================================
// [1] Alloc & Initialize Share Object:
//=====================================
// Allocates a new shared object and initialize its member
// It dynamically creates the "framesStorage"
// Return: allocatedObject (pointer to struct Share) passed by reference
struct Share *alloc_share(int32 ownerID, char *shareName, uint32 size, uint8 isWritable)
{
  // TODO: [PROJECT'26.IM#6] SHARED MEMORY - [1] alloc_share
  // Your code is here
  // Comment the following line
  // panic("alloc_share() is not implemented yet...!!");

  if (size == 0 || size > USER_HEAP_MAX - USER_HEAP_START || shareName == NULL)
    return NULL;
  uint32 alShrPgs = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  struct Share *bornShr = kmalloc(sizeof(struct Share));
  if (bornShr == NULL)
    return NULL;
  struct FrameInfo **bornShrFrms = kmalloc(alShrPgs * sizeof(struct FrameInfo *));
  if (bornShrFrms == NULL)
  {
    kfree(bornShr);
    return NULL;
  }
  memset(bornShrFrms, 0, alShrPgs * sizeof(struct FrameInfo *));

  memset(bornShr, 0, sizeof(struct Share));
  bornShr->ownerID = ownerID;
  strncpy(bornShr->name, shareName, NAMELEN - 1);
  bornShr->size = size;
  bornShr->references = 1;
  bornShr->isWritable = isWritable;
  bornShr->framesStorage = bornShrFrms;
  bornShr->handle = NULL;
  bornShr->ID = (int32)(((uint32)bornShr) & 0x7FFFFFFF);

  return bornShr;
}

//=========================
// [2] Create Share Object:
//=========================
int create_shared_object(int32 ownerID, char *shareName, uint32 size, uint8 isWritable, void *virtual_address)
{
  // TODO: [PROJECT'26.IM#6] SHARED MEMORY - [4] create_shared_object
  // Your code is here
  // Comment the following line
  // panic("create_shared_object() is not implemented yet...!!");

  struct Env *myenv = get_cpu_proc(); // The calling environment

  if (myenv == NULL || ownerID != myenv->env_id)
    return E_NO_SHARE;
  char mkShrName[NAMELEN];
  if (shrTakeName(shareName, mkShrName) < 0)
    return E_NO_SHARE;
  uint32 mkShrVA = (uint32)virtual_address;
  if (size == 0 || size > USER_HEAP_MAX - USER_HEAP_START ||
      (mkShrVA & (PAGE_SIZE - 1)) != 0 || mkShrVA < USER_HEAP_START || mkShrVA >= USER_HEAP_MAX)
    return E_NO_SHARE;
  uint32 mkShrPgs = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  if (mkShrPgs > (USER_HEAP_MAX - mkShrVA) / PAGE_SIZE)
    return E_NO_SHARE;
  for (uint32 mkShrChkIt = 0; mkShrChkIt < mkShrPgs; mkShrChkIt++)
  {
    uint32 mkShrChkVA = mkShrVA + mkShrChkIt * PAGE_SIZE;
    uint32 mkShrPde = myenv->env_page_directory[PDX(mkShrChkVA)];
    if (mkShrPde == 0)
      continue;
    if ((mkShrPde & PERM_PRESENT) == 0)
      return E_NO_SHARE;
    uint32 *mkShrTbl = NULL;
    if (get_frame_info(myenv->env_page_directory, mkShrChkVA, &mkShrTbl) != NULL)
      return E_NO_SHARE;
  }
  if (find_share(ownerID, mkShrName) != E_SHARED_MEM_NOT_EXISTS)
    return E_SHARED_MEM_EXISTS;

  struct ShareHandle *mkShrHndl = allocate_share_handle(myenv);
  if (mkShrHndl == NULL)
    return E_NO_SHARE_HANDLE;
  struct Share *mkShr = alloc_share(ownerID, mkShrName, size, isWritable);
  if (mkShr == NULL)
  {
    free_share_handle(myenv, mkShrHndl);
    return E_NO_SHARE;
  }
  for (uint32 mkShrMapIt = 0; mkShrMapIt < mkShrPgs; mkShrMapIt++)
  {
    uint32 mkShrMapVA = mkShrVA + mkShrMapIt * PAGE_SIZE;
    struct FrameInfo *mkShrFrm = NULL;
    allocate_frame(&mkShrFrm);
    map_frame(myenv->env_page_directory, mkShrFrm, mkShrMapVA, PERM_USER | PERM_WRITEABLE | PERM_UHPAGE);
    memset((void *)mkShrMapVA, 0, PAGE_SIZE);
    mkShr->framesStorage[mkShrMapIt] = mkShrFrm;
  }
  int32 mkShrId = mkShr->ID;
  strcpy(mkShrHndl->name, mkShrName);
  mkShrHndl->ID = mkShrId;
  mkShr->handle = mkShrHndl;
  acquire_kspinlock(&AllShares.shareslock);
  {
    LIST_INSERT_TAIL(&(AllShares.shares_list), mkShr);
  }
  release_kspinlock(&AllShares.shareslock);
  acquire_kspinlock(&(myenv->shareHandles.handleslock));
  {
    LIST_INSERT_TAIL(&(myenv->shareHandles.share_handles_list), mkShrHndl);
  }
  release_kspinlock(&(myenv->shareHandles.handleslock));

  return mkShrId;
}

//==============================
// [3] Get Info of Share Object:
//==============================
int get_share_info(int32 ownerID, char *shareName, int *size)
{
  // TODO: [PROJECT'26.IM#6] SHARED MEMORY - [2] get_share_info
  // Your code is here
  // Comment the following line
  // panic("get_share_info() is not implemented yet...!!");

  struct Env *askShrEnv = get_cpu_proc();
  char askShrName[NAMELEN];
  if (askShrEnv == NULL || shrTakeName(shareName, askShrName) < 0)
    return E_INVAL;
  if (!shrIntOk(askShrEnv, (uint32)size))
    return E_INVAL;
  *size = 0;

  struct Env *askShrOwner = NULL;
  if (envid2env(ownerID, &askShrOwner, 0) != 0 || askShrOwner == NULL)
    return E_SHARED_MEM_NOT_EXISTS;
  int askShrId = find_share(ownerID, askShrName);
  if (askShrId < 0)
    return E_SHARED_MEM_NOT_EXISTS;
  int askShrSz = 0;
  int askShrHit = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share *askShr = shrById(askShrId);
    if (askShr != NULL)
    {
      askShrSz = askShr->size;
      askShrHit = 1;
    }
  }
  release_kspinlock(&AllShares.shareslock);
  if (!askShrHit)
    return E_SHARED_MEM_NOT_EXISTS;

  *size = askShrSz;

  return askShrId;
}

//======================
// [4] Get Share Object:
//======================
int get_shared_object(int shareID, void *virtual_address)
{
  // TODO: [PROJECT'26.IM#6] SHARED MEMORY - [6] get_shared_object
  // Your code is here
  // Comment the following line
  // panic("get_shared_object() is not implemented yet...!!");

  struct Env *myenv = get_cpu_proc(); // The calling environment
  if (myenv == NULL)
    return E_SHARED_MEM_NOT_EXISTS;

  uint32 gtShrPgs = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share *gtShrPeek = shrById(shareID);
    if (gtShrPeek != NULL)
      gtShrPgs = ROUNDUP(gtShrPeek->size, PAGE_SIZE) / PAGE_SIZE;
  }
  release_kspinlock(&AllShares.shareslock);
  if (gtShrPgs == 0)
    return E_SHARED_MEM_NOT_EXISTS;
  uint32 gtShrVA = (uint32)virtual_address;
  if ((gtShrVA & (PAGE_SIZE - 1)) != 0 || gtShrVA < USER_HEAP_START || gtShrVA >= USER_HEAP_MAX ||
      gtShrPgs > (USER_HEAP_MAX - gtShrVA) / PAGE_SIZE)
    return E_INVAL;
  for (uint32 gtShrChkIt = 0; gtShrChkIt < gtShrPgs; gtShrChkIt++)
  {
    uint32 gtShrChkVA = gtShrVA + gtShrChkIt * PAGE_SIZE;
    uint32 gtShrPde = myenv->env_page_directory[PDX(gtShrChkVA)];
    if (gtShrPde == 0)
      continue;
    if ((gtShrPde & PERM_PRESENT) == 0)
      return E_INVAL;
    uint32 *gtShrTbl = NULL;
    if (get_frame_info(myenv->env_page_directory, gtShrChkVA, &gtShrTbl) != NULL)
      return E_INVAL;
  }

  struct FrameInfo **gtShrFrms = NULL;
  uint8 gtShrCanWr = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share *gtShr = shrById(shareID);
    if (gtShr != NULL && ROUNDUP(gtShr->size, PAGE_SIZE) / PAGE_SIZE == gtShrPgs)
    {
      gtShrFrms = gtShr->framesStorage;
      gtShrCanWr = gtShr->isWritable;
      gtShr->references++;
    }
  }
  release_kspinlock(&AllShares.shareslock);
  if (gtShrFrms == NULL)
    return E_SHARED_MEM_NOT_EXISTS;

  for (uint32 gtShrMapIt = 0; gtShrMapIt < gtShrPgs; gtShrMapIt++)
  {
    map_frame(myenv->env_page_directory, gtShrFrms[gtShrMapIt], gtShrVA + gtShrMapIt * PAGE_SIZE,
              PERM_USER | (gtShrCanWr ? PERM_WRITEABLE : 0) | PERM_UHPAGE);
  }

  return 0;
}

//==================================================================================//
//============================== BONUS FUNCTIONS ===================================//
//==================================================================================//
//=========================
// [1] Delete Share Object:
//=========================
// delete the given shared object from the "shares_list"
// it should free its framesStorage and the share object itself
void free_share(struct Share *ptrShare)
{
  // TODO: [PROJECT'26.BONUS#4] EXIT #2 - [4] free_share
  // Your code is here
  // Comment the following line
  panic("free_share() is not implemented yet...!!");
}

//=========================
// [2] Free Share Object:
//=========================
int delete_shared_object(struct Env *e, int shareID, void *startVA)
{
  // TODO: [PROJECT'26.BONUS#4] EXIT #2 - [5] delete_shared_object
  // Your code is here
  // Comment the following line
  panic("delete_shared_object() is not implemented yet...!!");
}
