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


static int shrTakeName_hind(const char * usrName_hind, char * safeName_hind) {
  uint32 nameAddr_hind = (uint32)usrName_hind;
  if (usrName_hind == NULL || CHECK_IF_KERNEL_ADDRESS(nameAddr_hind))
    return -1;
  uint32 nameRoom_hind = USER_TOP - nameAddr_hind;
  uint32 nameCap_hind = (nameRoom_hind < NAMELEN) ? nameRoom_hind : NAMELEN;
  uint32 nameLen_hind = strnlen(usrName_hind, nameCap_hind);
  if (nameLen_hind == nameCap_hind)
    return -1;
  strncpy(safeName_hind, usrName_hind, nameLen_hind);
  safeName_hind[ nameLen_hind ] = '\0';

  return 0;
}

static struct Share * shrById_hind(int32 wantedId_hind) {
  struct Share * hitShrIt_hind = NULL;
  LIST_FOREACH(hitShrIt_hind, &(AllShares.shares_list), Share) {
    if (hitShrIt_hind->ID == wantedId_hind)
      return hitShrIt_hind;
  }

  return NULL;
}

static int shrIntOk_hind(struct Env * chkEnv_hind, uint32 intAddr_hind) {
  const uint32 needPerm_hind = PERM_PRESENT | PERM_USER | PERM_WRITEABLE;
  if (intAddr_hind == 0 || intAddr_hind > USER_TOP - sizeof(int))
    return 0;
  for (uint32 chkVAIt_hind = ROUNDDOWN(intAddr_hind, PAGE_SIZE); chkVAIt_hind <= ROUNDDOWN(intAddr_hind + sizeof(int) - 1, PAGE_SIZE); chkVAIt_hind += PAGE_SIZE) {
    if ((chkEnv_hind->env_page_directory[ PDX(chkVAIt_hind) ] & needPerm_hind) != needPerm_hind)
      return 0;
    int chkPerm_hind = pt_get_page_permissions(chkEnv_hind->env_page_directory, chkVAIt_hind);
    if (chkPerm_hind == -1 || ((uint32)chkPerm_hind & needPerm_hind) != needPerm_hind)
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
  uint32 alPgs_hind = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  struct Share * bornShr_hind = kmalloc(sizeof(struct Share));
  if (bornShr_hind == NULL)
    return NULL;
  struct FrameInfo ** bornFrms_hind = kmalloc(alPgs_hind * sizeof(struct FrameInfo *));
  if (bornFrms_hind == NULL) {
    kfree(bornShr_hind);
    return NULL;
  }
  memset(bornFrms_hind, 0, alPgs_hind * sizeof(struct FrameInfo *));

  memset(bornShr_hind, 0, sizeof(struct Share));
  bornShr_hind->ownerID = ownerID;
  strncpy(bornShr_hind->name, shareName, NAMELEN - 1);
  bornShr_hind->size = size;
  bornShr_hind->references = 1;
  bornShr_hind->isWritable = isWritable;
  bornShr_hind->framesStorage = bornFrms_hind;
  bornShr_hind->handle = NULL;
  bornShr_hind->ID = (int32)(((uint32)bornShr_hind) & 0x7FFFFFFF);

  return bornShr_hind;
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
  char mkName_hind[ NAMELEN ];
  if (shrTakeName_hind(shareName, mkName_hind) < 0)
    return E_NO_SHARE;
  uint32 mkVA_hind = (uint32)virtual_address;
  if (size == 0 || size > USER_HEAP_MAX - USER_HEAP_START ||
    (mkVA_hind & (PAGE_SIZE - 1)) != 0 || mkVA_hind < USER_HEAP_START || mkVA_hind >= USER_HEAP_MAX)
    return E_NO_SHARE;
  uint32 mkPgs_hind = ROUNDUP(size, PAGE_SIZE) / PAGE_SIZE;
  if (mkPgs_hind > (USER_HEAP_MAX - mkVA_hind) / PAGE_SIZE)
    return E_NO_SHARE;
  for (uint32 mkChkIt_hind = 0; mkChkIt_hind < mkPgs_hind; mkChkIt_hind++) {
    uint32 mkChkVA_hind = mkVA_hind + mkChkIt_hind * PAGE_SIZE;
    uint32 mkPde_hind = myenv->env_page_directory[ PDX(mkChkVA_hind) ];
    if (mkPde_hind == 0)
      continue;
    if ((mkPde_hind & PERM_PRESENT) == 0)
      return E_NO_SHARE;
    uint32 * mkTbl_hind = NULL;
    if (get_frame_info(myenv->env_page_directory, mkChkVA_hind, &mkTbl_hind) != NULL)
      return E_NO_SHARE;
  }
  if (find_share(ownerID, mkName_hind) != E_SHARED_MEM_NOT_EXISTS)
    return E_SHARED_MEM_EXISTS;

  struct ShareHandle * mkHndl_hind = allocate_share_handle(myenv);
  if (mkHndl_hind == NULL)
    return E_NO_SHARE_HANDLE;
  struct Share * mkShr_hind = alloc_share(ownerID, mkName_hind, size, isWritable);
  if (mkShr_hind == NULL) {
    free_share_handle(myenv, mkHndl_hind);
    return E_NO_SHARE;
  }
  for (uint32 mkMapIt_hind = 0; mkMapIt_hind < mkPgs_hind; mkMapIt_hind++) {
    uint32 mkMapVA_hind = mkVA_hind + mkMapIt_hind * PAGE_SIZE;
    struct FrameInfo * mkFrm_hind = NULL;
    allocate_frame(&mkFrm_hind);
    map_frame(myenv->env_page_directory, mkFrm_hind, mkMapVA_hind, PERM_USER | PERM_WRITEABLE | PERM_UHPAGE);
    memset((void *)mkMapVA_hind, 0, PAGE_SIZE);
    mkShr_hind->framesStorage[ mkMapIt_hind ] = mkFrm_hind;
  }
  int32 mkId_hind = mkShr_hind->ID;
  strcpy(mkHndl_hind->name, mkName_hind);
  mkHndl_hind->ID = mkId_hind;
  mkShr_hind->handle = mkHndl_hind;
  acquire_kspinlock(&AllShares.shareslock);
  {
    LIST_INSERT_TAIL(&(AllShares.shares_list), mkShr_hind);
  }
  release_kspinlock(&AllShares.shareslock);
  acquire_kspinlock(&(myenv->shareHandles.handleslock));
  {
    LIST_INSERT_TAIL(&(myenv->shareHandles.share_handles_list), mkHndl_hind);
  }
  release_kspinlock(&(myenv->shareHandles.handleslock));

  return mkId_hind;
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

  struct Env * askEnv_hind = get_cpu_proc();
  char askName_hind[ NAMELEN ];
  if (askEnv_hind == NULL || shrTakeName_hind(shareName, askName_hind) < 0)
    return E_INVAL;
  if (!shrIntOk_hind(askEnv_hind, (uint32)size))
    return E_INVAL;
  *size = 0;

  struct Env * askOwner_hind = NULL;
  if (envid2env(ownerID, &askOwner_hind, 0) != 0 || askOwner_hind == NULL)
    return E_SHARED_MEM_NOT_EXISTS;
  int askId_hind = find_share(ownerID, askName_hind);
  if (askId_hind < 0)
    return E_SHARED_MEM_NOT_EXISTS;
  int askSz_hind = 0;
  int askHit_hind = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share * askShr_hind = shrById_hind(askId_hind);
    if (askShr_hind != NULL) {
      askSz_hind = askShr_hind->size;
      askHit_hind = 1;
    }
  }
  release_kspinlock(&AllShares.shareslock);
  if (!askHit_hind)
    return E_SHARED_MEM_NOT_EXISTS;

  *size = askSz_hind;

  return askId_hind;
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

  uint32 gtPgs_hind = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share * gtPeek_hind = shrById_hind(shareID);
    if (gtPeek_hind != NULL)
      gtPgs_hind = ROUNDUP(gtPeek_hind->size, PAGE_SIZE) / PAGE_SIZE;
  }
  release_kspinlock(&AllShares.shareslock);
  if (gtPgs_hind == 0)
    return E_SHARED_MEM_NOT_EXISTS;
  uint32 gtVA_hind = (uint32)virtual_address;
  if ((gtVA_hind & (PAGE_SIZE - 1)) != 0 || gtVA_hind < USER_HEAP_START || gtVA_hind >= USER_HEAP_MAX ||
    gtPgs_hind > (USER_HEAP_MAX - gtVA_hind) / PAGE_SIZE)
    return E_INVAL;
  for (uint32 gtChkIt_hind = 0; gtChkIt_hind < gtPgs_hind; gtChkIt_hind++) {
    uint32 gtChkVA_hind = gtVA_hind + gtChkIt_hind * PAGE_SIZE;
    uint32 gtPde_hind = myenv->env_page_directory[ PDX(gtChkVA_hind) ];
    if (gtPde_hind == 0)
      continue;
    if ((gtPde_hind & PERM_PRESENT) == 0)
      return E_INVAL;
    uint32 * gtTbl_hind = NULL;
    if (get_frame_info(myenv->env_page_directory, gtChkVA_hind, &gtTbl_hind) != NULL)
      return E_INVAL;
  }

  struct FrameInfo ** gtFrms_hind = NULL;
  uint8 gtCanWr_hind = 0;
  acquire_kspinlock(&AllShares.shareslock);
  {
    struct Share * gtShr_hind = shrById_hind(shareID);
    if (gtShr_hind != NULL && ROUNDUP(gtShr_hind->size, PAGE_SIZE) / PAGE_SIZE == gtPgs_hind) {
      gtFrms_hind = gtShr_hind->framesStorage;
      gtCanWr_hind = gtShr_hind->isWritable;
      gtShr_hind->references++;
    }
  }
  release_kspinlock(&AllShares.shareslock);
  if (gtFrms_hind == NULL)
    return E_SHARED_MEM_NOT_EXISTS;

  for (uint32 gtMapIt_hind = 0; gtMapIt_hind < gtPgs_hind; gtMapIt_hind++) {
    map_frame(myenv->env_page_directory, gtFrms_hind[ gtMapIt_hind ], gtVA_hind + gtMapIt_hind * PAGE_SIZE,
        PERM_USER | (gtCanWr_hind ? PERM_WRITEABLE : 0) | PERM_UHPAGE);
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
    if (shrById_hind(ptrShare->ID) == ptrShare)
      LIST_REMOVE(&(AllShares.shares_list), ptrShare);
  }
  release_kspinlock(&AllShares.shareslock);

  struct Env * deadOwner_hindB = NULL;
  struct ShareHandle * deadHndl_hindB = ptrShare->handle;
  if (deadHndl_hindB != NULL && envid2env(ptrShare->ownerID, &deadOwner_hindB, 0) == 0 && deadOwner_hindB != NULL) {
    acquire_kspinlock(&(deadOwner_hindB->shareHandles.handleslock));
    {
      struct ShareHandle * hndlIt_hindB = NULL;
      LIST_FOREACH(hndlIt_hindB, &(deadOwner_hindB->shareHandles.share_handles_list), ShareHandle) {
        if (hndlIt_hindB == deadHndl_hindB && hndlIt_hindB->ID == ptrShare->ID) {
          LIST_REMOVE(&(deadOwner_hindB->shareHandles.share_handles_list), hndlIt_hindB);
          free_share_handle(deadOwner_hindB, hndlIt_hindB);
          break;
        }
      }
    }
    release_kspinlock(&(deadOwner_hindB->shareHandles.handleslock));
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
  uint32 dlVA_hindB = (uint32)startVA;
  if ((dlVA_hindB & (PAGE_SIZE - 1)) != 0 || dlVA_hindB < USER_HEAP_START || dlVA_hindB >= USER_HEAP_MAX)
    return E_INVAL;
  struct Share * dlShr_hindB = NULL;
  uint32 dlPgs_hindB = 0;
  int dlRes_hindB = 0;
  int dlLastRef_hindB = 0;

  acquire_kspinlock(&AllShares.shareslock);
  {
    dlShr_hindB = shrById_hind(shareID);
    if (dlShr_hindB == NULL) {
      dlRes_hindB = E_SHARED_MEM_NOT_EXISTS;
    } else {
      dlPgs_hindB = ROUNDUP(dlShr_hindB->size, PAGE_SIZE) / PAGE_SIZE;
      if (dlPgs_hindB > (USER_HEAP_MAX - dlVA_hindB) / PAGE_SIZE)
        dlRes_hindB = E_INVAL;
      for (uint32 dlChkIt_hindB = 0; dlRes_hindB == 0 && dlChkIt_hindB < dlPgs_hindB; dlChkIt_hindB++) {
        uint32 dlChkVA_hindB = dlVA_hindB + dlChkIt_hindB * PAGE_SIZE;
        uint32 * dlTbl_hindB = NULL;
        if ((e->env_page_directory[ PDX(dlChkVA_hindB) ] & PERM_PRESENT) == 0 ||
          get_frame_info(e->env_page_directory, dlChkVA_hindB, &dlTbl_hindB) != dlShr_hindB->framesStorage[ dlChkIt_hindB ])
          dlRes_hindB = E_INVAL;
      }
      if (dlRes_hindB == 0) {
        dlShr_hindB->references--;
        if (dlShr_hindB->references == 0) {
          LIST_REMOVE(&(AllShares.shares_list), dlShr_hindB);
          dlLastRef_hindB = 1;
        }
      }
    }
  }
  release_kspinlock(&AllShares.shareslock);
  if (dlRes_hindB < 0)
    return dlRes_hindB;
  for (uint32 dlUnmapIt_hindB = 0; dlUnmapIt_hindB < dlPgs_hindB; dlUnmapIt_hindB++) {
    uint32 dlUnmapVA_hindB = dlVA_hindB + dlUnmapIt_hindB * PAGE_SIZE;
    unmap_frame(e->env_page_directory, dlUnmapVA_hindB);
    pt_set_page_permissions(e->env_page_directory, dlUnmapVA_hindB, 0, PERM_UHPAGE);
  }

  if (dlLastRef_hindB)
    free_share(dlShr_hindB);

  return 0;
}
