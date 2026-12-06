/*
 * ipc.c
 *
 *  Created on: Sep 28, 2026
 *      Author: HP
 */
#include <kern/ipc/ipc.h>
#include <inc/error.h>
#include <inc/string.h>
#include <inc/memlayout.h>
#include <kern/cpu/cpu.h>
#include <kern/cpu/sched.h>
#include <kern/proc/user_environment.h>
#include <kern/mem/kheap.h>
#include <kern/mem/memory_manager.h>

#if defined(__GNUC__) && (__GNUC__ >= 9)
#pragma GCC diagnostic ignored "-Waddress-of-packed-member"
#endif

static struct Mailbox prvKicBoxes[NENV];
static uint8 prvKicAlive[NENV];
static uint32 prvKicGen[NENV];

static inline int
prvKicSlot(struct Env *slotKicOwner)
{
  int slotKicNo = slotKicOwner - envs;

  if (slotKicNo < 0 || slotKicNo >= NENV)
    return -1;

  return slotKicNo;
}

static inline int
msgKicPtrOk(struct Message *chkKicMsg)
{
  uint32 msgKicAddr = (uint32)chkKicMsg;

  return (chkKicMsg != NULL && msgKicAddr < USER_TOP && (USER_TOP - msgKicAddr) >= sizeof(struct Message));
}

static void
tellKicSndGone(struct Env *goneKicEnv, struct Env *toldKicEnv)
{
  if (toldKicEnv == goneKicEnv)
    return;
  int toldKicSlot = prvKicSlot(toldKicEnv);
  struct Mailbox *toldKicBox = toldKicEnv->myMailBox;
  if (toldKicSlot < 0 || toldKicBox == NULL)
    return;

  struct Message *goneKicNote = kmalloc(sizeof(struct Message));
  if (goneKicNote == NULL)
    return;
  memset(goneKicNote, 0, sizeof(struct Message));
  goneKicNote->senderID = goneKicEnv->env_id;
  goneKicNote->receiverID = toldKicEnv->env_id;
  goneKicNote->type = MSG_SEND_INV_MB;
  goneKicNote->length = 0;

  acquire_kspinlock(&(toldKicBox->lk));
  if (prvKicAlive[toldKicSlot] && toldKicEnv->myMailBox == toldKicBox && toldKicBox->msgsCnt < toldKicBox->msgsMaxCnt)
  {
    LIST_INSERT_TAIL(&(toldKicBox->messages), goneKicNote);
    toldKicBox->msgsCnt++;
    wakeup_one(&(toldKicBox->blockedReceivers));
    goneKicNote = NULL;
  }
  release_kspinlock(&(toldKicBox->lk));

  if (goneKicNote != NULL)
    kfree(goneKicNote);
}

static struct Mailbox pubKicBoxes[MB_MAX_LIST_SIZE];
static uint8 pubKicAlive[MB_MAX_LIST_SIZE];
static uint32 pubKicGen[MB_MAX_LIST_SIZE];
static struct kspinlock boxKicListLk;

static inline int
pubKicIdx(struct Mailbox *idxKicBox)
{
  if (idxKicBox < &(pubKicBoxes[0]) || idxKicBox >= &(pubKicBoxes[MB_MAX_LIST_SIZE]))
    return -1;
  return idxKicBox - pubKicBoxes;
}

static inline int
qKicGrab(void)
{
  int grabKicHad = holding_kspinlock(&ProcessQueues.qlock);

  if (!grabKicHad)
    acquire_kspinlock(&ProcessQueues.qlock);
  return grabKicHad;
}
static inline void
qKicDrop(int dropKicHad)
{
  if (!dropKicHad)
    release_kspinlock(&ProcessQueues.qlock);
}

static struct MailboxHandle *
hndlKicByVal(struct Env *valKicEnv, uint32 valKicNum)
{
  uint32 valKicAddr = valKicNum | 0x80000000;
  struct MailboxHandle *valKicHndlIt = NULL;

  LIST_FOREACH(valKicHndlIt, &(valKicEnv->mailboxHandles.mailbox_handles_list), MailboxHandle)
  {
    if ((uint32)valKicHndlIt == valKicAddr)
      return valKicHndlIt;
  }
  return NULL;
}

static struct MailboxHandle *
hndlKicByBox(struct Env *boxKicEnv, struct Mailbox *boxKicSought, int boxKicRole)
{
  struct MailboxHandle *boxKicHndlIt = NULL;

  LIST_FOREACH(boxKicHndlIt, &(boxKicEnv->mailboxHandles.mailbox_handles_list), MailboxHandle)
  {
    if (boxKicHndlIt->mailboxVA == (uint32)boxKicSought && (boxKicRole == 0 || boxKicHndlIt->connectionType == boxKicRole))
      return boxKicHndlIt;
  }
  return NULL;
}

static int
pubKicMayUse(struct Mailbox *useKicBox, int useKicIdx, struct Env *useKicEnv, uint8 useKicRole)
{
  if (!pubKicAlive[useKicIdx])
    return E_MB_NOT_EXIST;
  if (useKicBox->ownerID == useKicEnv->env_id)
    return 0;
  uint32 *useKicList = (useKicRole == MB_SENDER) ? useKicBox->senders : useKicBox->receivers;
  int useKicCap = (useKicRole == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
  for (int useKicIt = 0; useKicIt < useKicCap; useKicIt++)
  {
    if (useKicList[useKicIt] == useKicEnv->env_id)
      return 0;
  }
  return E_MB_INV_REQUEST;
}

static int
takeKicBoxName(const char *rawKicName, char *cleanKicName)
{
  uint32 rawKicAddr = (uint32)rawKicName;

  if (rawKicName == NULL || CHECK_IF_KERNEL_ADDRESS(rawKicAddr))
    return -1;
  uint32 rawKicRoom = USER_TOP - rawKicAddr;
  uint32 rawKicCap = (rawKicRoom < NAMELEN) ? rawKicRoom : NAMELEN;
  uint32 rawKicLen = strnlen(rawKicName, rawKicCap);
  if (rawKicLen == rawKicCap)
    return -1;
  strncpy(cleanKicName, rawKicName, rawKicLen);
  cleanKicName[rawKicLen] = '\0';
  return 0;
}

static void
tellKicPubGone(uint32 fromKicId, struct Env *hearKicEnv, uint8 noteKicKind)
{
  int hearKicSlot = prvKicSlot(hearKicEnv);
  struct Mailbox *hearKicBox = hearKicEnv->myMailBox;

  if (hearKicSlot < 0 || hearKicBox == NULL)
    return;

  struct Message *pubKicNote = kmalloc(sizeof(struct Message));
  if (pubKicNote == NULL)
    return;
  memset(pubKicNote, 0, sizeof(struct Message));
  pubKicNote->senderID = fromKicId;
  pubKicNote->receiverID = hearKicEnv->env_id;
  pubKicNote->type = noteKicKind;
  pubKicNote->length = 0;

  acquire_kspinlock(&(hearKicBox->lk));
  if (prvKicAlive[hearKicSlot] && hearKicEnv->myMailBox == hearKicBox && hearKicBox->msgsCnt < hearKicBox->msgsMaxCnt)
  {
    LIST_INSERT_TAIL(&(hearKicBox->messages), pubKicNote);
    hearKicBox->msgsCnt++;
    int noteKicHad = qKicGrab();
    wakeup_one(&(hearKicBox->blockedReceivers));
    qKicDrop(noteKicHad);
    pubKicNote = NULL;
  }
  release_kspinlock(&(hearKicBox->lk));

  if (pubKicNote != NULL)
    kfree(pubKicNote);
}

static int
wipeKicPubBox(struct Mailbox *wipeKicBox)
{
  int wipeKicIdx = pubKicIdx(wipeKicBox);

  if (wipeKicIdx < 0)
    return E_MB_NOT_EXIST;

  acquire_kspinlock(&boxKicListLk);
  acquire_kspinlock(&(wipeKicBox->lk));
  if (!pubKicAlive[wipeKicIdx])
  {
    release_kspinlock(&(wipeKicBox->lk));
    release_kspinlock(&boxKicListLk);
    return E_MB_NOT_EXIST;
  }
  pubKicAlive[wipeKicIdx] = 0;
  pubKicGen[wipeKicIdx]++;
  LIST_REMOVE(&mailbox_list, wipeKicBox);
  release_kspinlock(&boxKicListLk);
  uint32 wipeKicOwner = wipeKicBox->ownerID;
  uint32 peerKicIds[1 + MB_MAX_SENDERS + MB_MAX_RECEIVERS];
  uint8 peerKicRoles[1 + MB_MAX_SENDERS + MB_MAX_RECEIVERS];
  int peerKicCnt = 0;
  if (wipeKicOwner != 0)
  {
    peerKicIds[peerKicCnt] = wipeKicOwner;
    peerKicRoles[peerKicCnt] = MB_OWNER;
    peerKicCnt++;
  }
  for (int wipeKicSndIt = 0; wipeKicSndIt < MB_MAX_SENDERS; wipeKicSndIt++)
  {
    if (wipeKicBox->senders[wipeKicSndIt] != 0)
    {
      peerKicIds[peerKicCnt] = wipeKicBox->senders[wipeKicSndIt];
      peerKicRoles[peerKicCnt] = MB_SENDER;
      peerKicCnt++;
    }
  }
  for (int wipeKicRcvIt = 0; wipeKicRcvIt < MB_MAX_RECEIVERS; wipeKicRcvIt++)
  {
    if (wipeKicBox->receivers[wipeKicRcvIt] != 0)
    {
      peerKicIds[peerKicCnt] = wipeKicBox->receivers[wipeKicRcvIt];
      peerKicRoles[peerKicCnt] = MB_RECEIVER;
      peerKicCnt++;
    }
  }

  struct Message *wipeKicMsg;
  while ((wipeKicMsg = LIST_FIRST(&(wipeKicBox->messages))) != NULL)
  {
    LIST_REMOVE(&(wipeKicBox->messages), wipeKicMsg);
    kfree(wipeKicMsg);
  }
  struct Env_Queue parkKicSnd, parkKicRcv;
  init_queue(&parkKicSnd);
  init_queue(&parkKicRcv);
  {
    int wipeKicHad = qKicGrab();
    struct Env *movedKicEnv;
    while ((movedKicEnv = dequeue(&(wipeKicBox->blockedSenders.queue))) != NULL)
      enqueue(&parkKicSnd, movedKicEnv);
    while ((movedKicEnv = dequeue(&(wipeKicBox->blockedReceivers.queue))) != NULL)
      enqueue(&parkKicRcv, movedKicEnv);
    qKicDrop(wipeKicHad);
  }
  memset(wipeKicBox->senders, 0, sizeof(wipeKicBox->senders));
  memset(wipeKicBox->receivers, 0, sizeof(wipeKicBox->receivers));
  memset(wipeKicBox->name, 0, NAMELEN);
  wipeKicBox->ownerID = 0;
  wipeKicBox->msgsCnt = 0;
  wipeKicBox->msgsMaxCnt = 0;

  for (int peerKicIt = 0; peerKicIt < peerKicCnt; peerKicIt++)
  {
    struct Env *peerKicEnv = NULL;
    if (envid2env(peerKicIds[peerKicIt], &peerKicEnv, 0) < 0 || peerKicEnv == NULL)
      continue;
    acquire_kspinlock(&(peerKicEnv->mailboxHandles.handleslock));
    struct MailboxHandle *peerKicHndl = hndlKicByBox(peerKicEnv, wipeKicBox, peerKicRoles[peerKicIt]);
    if (peerKicHndl != NULL)
    {
      LIST_REMOVE(&(peerKicEnv->mailboxHandles.mailbox_handles_list), peerKicHndl);
      free_mailbox_handle(peerKicEnv, peerKicHndl);
    }
    release_kspinlock(&(peerKicEnv->mailboxHandles.handleslock));
  }
  release_kspinlock(&(wipeKicBox->lk));

  struct Env *wakeKicEnv;
  while ((wakeKicEnv = dequeue(&parkKicSnd)) != NULL)
  {
    tellKicPubGone(wipeKicOwner, wakeKicEnv, MSG_SEND_INV_MB);
    int sndKicWakeHad = qKicGrab();
    sched_insert_ready(wakeKicEnv);
    qKicDrop(sndKicWakeHad);
  }
  while ((wakeKicEnv = dequeue(&parkKicRcv)) != NULL)
  {
    tellKicPubGone(wipeKicOwner, wakeKicEnv, MSG_RCV_INV_MB);
    int rcvKicWakeHad = qKicGrab();
    sched_insert_ready(wakeKicEnv);
    qKicDrop(rcvKicWakeHad);
  }
  return 0;
}

//==================================================================================//
//============================== GIVEN FUNCTIONS ===================================//
//==================================================================================//
/******************************************************************************/
// TODO: [PROJECT'26.IM#5] IPC#2 - [0] GIVEN FUNCTIONS
//=============================
//  [1] Allocate MailboxHandle:
//=============================
// Allocate MailboxHandle object from the local storage of the given env
// Return:
//	a) if found: new MailboxHandle object
//	b) else: NULL
struct MailboxHandle *allocate_mailbox_handle(struct Env *e)
{
  struct MailboxHandle *handle = LIST_FIRST(&(e->__fmbhl__));
  if (handle == NULL)
    return NULL;
  LIST_REMOVE(&(e->__fmbhl__), handle);
  return handle;
}
//===========================
// [2] Free MailboxHandle:
//===========================
// Free MailboxHandle object by adding it to the local storage of the given env
void free_mailbox_handle(struct Env *e, struct MailboxHandle *mailboxHandle)
{
  if (mailboxHandle == NULL)
    return;
  memset(mailboxHandle, 0, sizeof(struct MailboxHandle));
  LIST_INSERT_HEAD(&(e->__fmbhl__), mailboxHandle);
}
/******************************************************************************/

//=====================================================================================//
//============================== REQUIRED FUNCTIONS ===================================//
//=====================================================================================//

/**********************/
/*Kernel IPC Functions*/
/**********************/
int ipc_create_env_mailbox(struct Env *e, uint32 mailboxSize)
{
  // TODO: [PROJECT'26.IM#4] IPC#1 - [2] ipc_create_env_mailbox
  // Your code is here
  // Comment the following line
  // warn("Not Implemented Yet!");

  // Note: this function already called in initialize_environment(...)

  int crKicSlot = (e == NULL) ? -1 : prvKicSlot(e);

  if (crKicSlot < 0 || mailboxSize == 0 || mailboxSize > MB_MAX_MESSAGES)
    return E_MB_INV_REQUEST;
  struct Mailbox *crKicBox = &(prvKicBoxes[crKicSlot]);
  acquire_kspinlock(&(crKicBox->lk));
  {
    if (crKicBox->lk.name[0] == 0)
      strcpy(crKicBox->lk.name, "private mailbox lk");

    if (prvKicAlive[crKicSlot])
    {
      if (e->myMailBox == crKicBox)
      {
        release_kspinlock(&(crKicBox->lk));
        return 0;
      }
      if (e->myMailBox != NULL)
      {
        release_kspinlock(&(crKicBox->lk));
        return E_MB_INV_REQUEST;
      }
      prvKicAlive[crKicSlot] = 0;
      prvKicGen[crKicSlot]++;
      struct Message *staleKicMsg;
      while ((staleKicMsg = LIST_FIRST(&(crKicBox->messages))) != NULL)
      {
        LIST_REMOVE(&(crKicBox->messages), staleKicMsg);
        kfree(staleKicMsg);
      }
      wakeup_all(&(crKicBox->blockedSenders));
    }
    LIST_INIT(&(crKicBox->messages));
    crKicBox->msgsCnt = 0;
    crKicBox->msgsMaxCnt = mailboxSize;
    crKicBox->ownerID = 0;
    memset(crKicBox->name, 0, NAMELEN);
    memset(crKicBox->senders, 0, sizeof(crKicBox->senders));
    memset(crKicBox->receivers, 0, sizeof(crKicBox->receivers));
    int crKicHadQ = holding_kspinlock(&ProcessQueues.qlock);
    if (!crKicHadQ)
      acquire_kspinlock(&ProcessQueues.qlock);
    init_channel(&(crKicBox->blockedSenders), "private mb senders");
    init_channel(&(crKicBox->blockedReceivers), "private mb receivers");
    if (!crKicHadQ)
      release_kspinlock(&ProcessQueues.qlock);

    prvKicAlive[crKicSlot] = 1;
    e->myMailBox = crKicBox;
  }
  release_kspinlock(&(crKicBox->lk));
  return 0;
}
int ipc_delete_env_mailbox(struct Env *e)
{
  // TODO: [PROJECT'26.IM#4] IPC#1 - [3] ipc_delete_env_mailbox
  // Your code is here
  // Comment the following line
  // panic("ipc_delete_env_mailbox() is not implemented yet...!!");

  int dlKicSlot = (e == NULL) ? -1 : prvKicSlot(e);

  if (dlKicSlot < 0)
    return E_MB_INV_REQUEST;
  struct Mailbox *dlKicBox = e->myMailBox;
  if (dlKicBox == NULL)
    return E_MB_NOT_EXIST;
  acquire_kspinlock(&(dlKicBox->lk));
  if (!prvKicAlive[dlKicSlot] || e->myMailBox != dlKicBox)
  {
    release_kspinlock(&(dlKicBox->lk));
    return E_MB_NOT_EXIST;
  }
  prvKicAlive[dlKicSlot] = 0;
  prvKicGen[dlKicSlot]++;
  struct Message *dlKicMsg;
  while ((dlKicMsg = LIST_FIRST(&(dlKicBox->messages))) != NULL)
  {
    LIST_REMOVE(&(dlKicBox->messages), dlKicMsg);
    kfree(dlKicMsg);
  }
  dlKicBox->msgsCnt = 0;

  struct Env_Queue dlKicParked;
  init_queue(&dlKicParked);
  {
    int dlKicHadQ = holding_kspinlock(&ProcessQueues.qlock);
    if (!dlKicHadQ)
      acquire_kspinlock(&ProcessQueues.qlock);
    struct Env *dlKicMover;
    while ((dlKicMover = dequeue(&(dlKicBox->blockedSenders.queue))) != NULL)
      enqueue(&dlKicParked, dlKicMover);
    if (!dlKicHadQ)
      release_kspinlock(&ProcessQueues.qlock);
  }
  dlKicBox->ownerID = 0;
  memset(dlKicBox->name, 0, NAMELEN);
  dlKicBox->msgsMaxCnt = 0;
  memset(dlKicBox->senders, 0, sizeof(dlKicBox->senders));
  memset(dlKicBox->receivers, 0, sizeof(dlKicBox->receivers));
  e->myMailBox = NULL;
  release_kspinlock(&(dlKicBox->lk));
  {
    struct Env *dlKicWakee;
    while ((dlKicWakee = dequeue(&dlKicParked)) != NULL)
    {
      tellKicSndGone(e, dlKicWakee);

      int dlKicWakeHadQ = holding_kspinlock(&ProcessQueues.qlock);
      if (!dlKicWakeHadQ)
        acquire_kspinlock(&ProcessQueues.qlock);
      sched_insert_ready(dlKicWakee);
      if (!dlKicWakeHadQ)
        release_kspinlock(&ProcessQueues.qlock);
    }
  }

  return 0;
}

int ipc_get_mailbox(uint32 mailboxHandle, struct Mailbox **mb, uint8 connectType)
{
  // TODO: [PROJECT'26.IM#5] IPC#2 - [5] ipc_get_mailbox
  // Your code is here
  // Comment the following line
  // panic("ipc_get_mailbox() is not implemented yet...!!");

  /* Get a pointer to the mailbox object using the info from the given handle
   * "mb" is a return param (passed by reference)
   */

  struct Env *gmKicEnv = get_cpu_proc();

  if (gmKicEnv == NULL || mb == NULL)
    return E_MB_NOT_EXIST;
  acquire_kspinlock(&(gmKicEnv->mailboxHandles.handleslock));
  struct MailboxHandle *gmKicHndl = hndlKicByVal(gmKicEnv, mailboxHandle);
  if (gmKicHndl == NULL)
  {
    release_kspinlock(&(gmKicEnv->mailboxHandles.handleslock));
    return E_MB_NOT_EXIST;
  }
  uint32 gmKicBoxVA = gmKicHndl->mailboxVA;
  uint8 gmKicRole = gmKicHndl->connectionType;
  release_kspinlock(&(gmKicEnv->mailboxHandles.handleslock));

  struct Mailbox *gmKicBox = (struct Mailbox *)gmKicBoxVA;
  int gmKicIdx = pubKicIdx(gmKicBox);
  if (gmKicIdx < 0)
    return E_MB_NOT_EXIST;
  int gmKicRes = 0;
  acquire_kspinlock(&(gmKicBox->lk));
  if (!pubKicAlive[gmKicIdx])
  {
    gmKicRes = E_MB_NOT_EXIST;
  }
  else if (connectType == MB_OWNER)
  {
    if (gmKicRole != MB_OWNER || gmKicBox->ownerID != gmKicEnv->env_id)
      gmKicRes = E_MB_INV_OWNER;
  }
  else if (connectType == MB_SENDER || connectType == MB_RECEIVER)
  {
    if (gmKicRole == MB_OWNER)
    {
      if (gmKicBox->ownerID != gmKicEnv->env_id)
        gmKicRes = E_MB_INV_OWNER;
    }
    else if (gmKicRole != connectType)
    {
      gmKicRes = E_MB_INV_REQUEST;
    }
    else
    {
      gmKicRes = pubKicMayUse(gmKicBox, gmKicIdx, gmKicEnv, connectType);
    }
  }
  else
  {
    gmKicRes = E_MB_INV_REQUEST;
  }
  release_kspinlock(&(gmKicBox->lk));

  if (gmKicRes == 0)
    *mb = gmKicBox;
  return gmKicRes;
}

/*************************/
/*Kernel IPC System Calls*/
/*************************/
int sys_ipc_send(uint32 destMailboxHandle, struct Message *msg)
{
  // TODO: [PROJECT'26.IM#4] IPC#1 - [5] sys_ipc_send
  // Your code is here
  // Comment the following line
  // panic("sys_ipc_send() is not implemented yet...!!");

  struct Env *txKicEnv = get_cpu_proc();

  if (txKicEnv == NULL || !msgKicPtrOk(msg))
    return E_MB_INV_MSG;

  uint32 txKicFrom = msg->senderID;
  uint32 txKicTo = msg->receiverID;
  uint8 txKicKind = msg->type;
  uint16 txKicLen = 0;
  if (txKicKind < MSG_DATA || txKicKind > MSG_SHR_MEM)
    return E_MB_INV_MSG;
  if (txKicKind == MSG_DATA)
  {
    txKicLen = msg->length;
    if (txKicLen > MSG_MAX_SIZE)
      return E_MB_INV_MSG;
  }
  if (txKicFrom != txKicEnv->env_id)
    return E_MB_INV_MSG;

  struct Mailbox *txKicBox = NULL;
  struct Env *txKicDest = NULL;
  int txKicSlot = -1;
  if (destMailboxHandle == 0)
  {
    if (txKicTo == 0 || envid2env(txKicTo, &txKicDest, 0) < 0 || txKicDest == NULL)
      return E_MB_NOT_EXIST;
    txKicSlot = prvKicSlot(txKicDest);
    txKicBox = txKicDest->myMailBox;
    if (txKicSlot < 0 || txKicBox == NULL)
      return E_MB_NOT_EXIST;
  }
  else
  {
    int txKicBoxRes = ipc_get_mailbox(destMailboxHandle, &txKicBox, MB_SENDER);
    if (txKicBoxRes < 0)
      return txKicBoxRes;
    if (txKicBox == NULL)
      return E_MB_NOT_EXIST;
  }
  struct Message *txKicCopy = kmalloc(sizeof(struct Message));
  if (txKicCopy == NULL)
    return E_NO_MEM;
  memset(txKicCopy, 0, sizeof(struct Message));
  txKicCopy->senderID = txKicFrom;
  txKicCopy->receiverID = txKicTo;
  txKicCopy->type = txKicKind;
  if (txKicKind == MSG_DATA)
  {
    memcpy(txKicCopy->data, msg->data, txKicLen);
    txKicCopy->length = txKicLen;
  }
  else
  {
    txKicCopy->length = 0;
  }

  acquire_kspinlock(&(txKicBox->lk));
  uint32 txKicGen = 0;
  int txKicPubIdx = -1;
  if (txKicSlot >= 0)
  {
    if (!prvKicAlive[txKicSlot] || txKicDest->myMailBox != txKicBox)
    {
      release_kspinlock(&(txKicBox->lk));
      kfree(txKicCopy);
      return E_MB_NOT_EXIST;
    }
    txKicGen = prvKicGen[txKicSlot];
  }
  else
  {
    txKicPubIdx = pubKicIdx(txKicBox);
    int txKicAccess = (txKicPubIdx < 0) ? E_MB_NOT_EXIST : pubKicMayUse(txKicBox, txKicPubIdx, txKicEnv, MB_SENDER);
    if (txKicAccess < 0)
    {
      release_kspinlock(&(txKicBox->lk));
      kfree(txKicCopy);
      return txKicAccess;
    }
    txKicGen = pubKicGen[txKicPubIdx];
  }

  while (txKicBox->msgsCnt >= txKicBox->msgsMaxCnt)
  {
    sleep(&(txKicBox->blockedSenders), &(txKicBox->lk));
    if (txKicSlot >= 0 && (!prvKicAlive[txKicSlot] || prvKicGen[txKicSlot] != txKicGen))
    {
      release_kspinlock(&(txKicBox->lk));
      kfree(txKicCopy);
      return E_MB_NOT_EXIST;
    }
    if (txKicSlot < 0 && (!pubKicAlive[txKicPubIdx] || pubKicGen[txKicPubIdx] != txKicGen))
    {
      release_kspinlock(&(txKicBox->lk));
      kfree(txKicCopy);
      return E_MB_NOT_EXIST;
    }
  }

  LIST_INSERT_TAIL(&(txKicBox->messages), txKicCopy);
  txKicBox->msgsCnt++;
  wakeup_one(&(txKicBox->blockedReceivers));
  release_kspinlock(&(txKicBox->lk));

  return 0;
}
int sys_ipc_receive(uint32 srcMailboxHandle, struct Message *msg)
{
  // TODO: [PROJECT'26.IM#4] IPC#1 - [7] sys_ipc_receive
  // Your code is here
  // Comment the following line
  // panic("sys_ipc_receive() is not implemented yet...!!");

  struct Env *rxKicEnv = get_cpu_proc();

  if (rxKicEnv == NULL || !msgKicPtrOk(msg))
    return E_MB_INV_MSG;

  uint32 rxKicTo = msg->receiverID;
  uint32 rxKicWant = msg->length;
  if (rxKicWant > MSG_MAX_SIZE)
    return E_MB_INV_MSG;
  if (rxKicTo != rxKicEnv->env_id && rxKicTo != UINT_MAX)
    return E_MB_INV_MSG;
  struct Mailbox *rxKicBox = NULL;
  int rxKicSlot = -1;
  if (srcMailboxHandle == 0)
  {
    rxKicSlot = prvKicSlot(rxKicEnv);
    rxKicBox = rxKicEnv->myMailBox;
    if (rxKicSlot < 0 || rxKicBox == NULL)
      return E_MB_NOT_EXIST;
  }
  else
  {
    int rxKicBoxRes = ipc_get_mailbox(srcMailboxHandle, &rxKicBox, MB_RECEIVER);
    if (rxKicBoxRes < 0)
      return rxKicBoxRes;
    if (rxKicBox == NULL)
      return E_MB_NOT_EXIST;
  }

  acquire_kspinlock(&(rxKicBox->lk));
  uint32 rxKicGen = 0;
  int rxKicPubIdx = -1;
  if (rxKicSlot >= 0)
  {
    if (!prvKicAlive[rxKicSlot] || rxKicEnv->myMailBox != rxKicBox)
    {
      release_kspinlock(&(rxKicBox->lk));
      return E_MB_NOT_EXIST;
    }
    rxKicGen = prvKicGen[rxKicSlot];
  }
  else
  {
    rxKicPubIdx = pubKicIdx(rxKicBox);
    int rxKicAccess = (rxKicPubIdx < 0) ? E_MB_NOT_EXIST : pubKicMayUse(rxKicBox, rxKicPubIdx, rxKicEnv, MB_RECEIVER);
    if (rxKicAccess < 0)
    {
      release_kspinlock(&(rxKicBox->lk));
      return rxKicAccess;
    }
    rxKicGen = pubKicGen[rxKicPubIdx];
  }
  while (rxKicBox->msgsCnt == 0 || LIST_FIRST(&(rxKicBox->messages)) == NULL)
  {
    sleep(&(rxKicBox->blockedReceivers), &(rxKicBox->lk));
    if (rxKicSlot >= 0 && (!prvKicAlive[rxKicSlot] || prvKicGen[rxKicSlot] != rxKicGen))
    {
      release_kspinlock(&(rxKicBox->lk));
      return E_MB_NOT_EXIST;
    }
    if (rxKicSlot < 0 && (!pubKicAlive[rxKicPubIdx] || pubKicGen[rxKicPubIdx] != rxKicGen))
    {
      release_kspinlock(&(rxKicBox->lk));
      return E_MB_NOT_EXIST;
    }
  }

  struct Message *rxKicMsg = LIST_FIRST(&(rxKicBox->messages));
  LIST_REMOVE(&(rxKicBox->messages), rxKicMsg);
  rxKicBox->msgsCnt--;

  wakeup_one(&(rxKicBox->blockedSenders));
  if (rxKicBox->msgsCnt == 0)
    wakeup_all(&(rxKicBox->blockedSenders));
  release_kspinlock(&(rxKicBox->lk));
  msg->senderID = rxKicMsg->senderID;
  msg->receiverID = rxKicMsg->receiverID;
  msg->type = rxKicMsg->type;
  if (rxKicMsg->type == MSG_DATA)
  {
    uint32 rxKicCopyLen = (rxKicMsg->length < rxKicWant) ? rxKicMsg->length : rxKicWant;
    if (rxKicCopyLen > 0)
      memcpy(msg->data, rxKicMsg->data, rxKicCopyLen);
    if (rxKicWant > rxKicCopyLen)
      memset(msg->data + rxKicCopyLen, 0, rxKicWant - rxKicCopyLen);
    msg->length = rxKicMsg->length;
  }
  else
  {
    msg->length = 0;
  }

  kfree(rxKicMsg);

  return 0;
}
int sys_ipc_create_mailbox(char *mailboxName)
{
  // TODO: [PROJECT'26.IM#5] IPC#2 - [1] sys_ipc_create_mailbox
  // Your code is here
  // Comment the following line
  // panic("sys_ipc_create_mailbox() is not implemented yet...!!");

  struct Env *nwKicEnv = get_cpu_proc();

  if (nwKicEnv == NULL)
    return E_MB_INV_REQUEST;
  char nwKicName[NAMELEN];
  if (takeKicBoxName(mailboxName, nwKicName) < 0)
    return E_MB_INV_REQUEST;
  uint32 nwKicOwner = nwKicEnv->env_id;
  acquire_kspinlock(&boxKicListLk);
  if (boxKicListLk.name[0] == 0)
    strcpy(boxKicListLk.name, "public mailbox list lk");

  struct Mailbox *nwKicDupIt = NULL;
  LIST_FOREACH(nwKicDupIt, &mailbox_list, Mailbox)
  {
    if (nwKicDupIt->ownerID == nwKicOwner && strcmp(nwKicDupIt->name, nwKicName) == 0)
    {
      release_kspinlock(&boxKicListLk);
      return E_MB_EXIST;
    }
  }
  if (LIST_SIZE(&mailbox_list) >= MB_MAX_LIST_SIZE)
  {
    release_kspinlock(&boxKicListLk);
    return E_MB_LIST_FULL;
  }
  acquire_kspinlock(&(nwKicEnv->mailboxHandles.handleslock));
  int nwKicNoRoom = (LIST_SIZE(&(nwKicEnv->mailboxHandles.mailbox_handles_list)) >= MB_MAX_HANDLES);
  release_kspinlock(&(nwKicEnv->mailboxHandles.handleslock));
  if (nwKicNoRoom)
  {
    release_kspinlock(&boxKicListLk);
    return E_MB_HANDLES_FULL;
  }

  int nwKicIdx = -1;
  for (int nwKicSeekIt = 0; nwKicSeekIt < MB_MAX_LIST_SIZE; nwKicSeekIt++)
  {
    if (!pubKicAlive[nwKicSeekIt])
    {
      nwKicIdx = nwKicSeekIt;
      break;
    }
  }
  if (nwKicIdx < 0)
  {
    release_kspinlock(&boxKicListLk);
    return E_NO_MEM;
  }
  struct Mailbox *nwKicBox = &(pubKicBoxes[nwKicIdx]);
  acquire_kspinlock(&(nwKicBox->lk));
  if (nwKicBox->lk.name[0] == 0)
    strcpy(nwKicBox->lk.name, "public mailbox lk");
  LIST_INIT(&(nwKicBox->messages));
  nwKicBox->msgsCnt = 0;
  nwKicBox->msgsMaxCnt = MB_MAX_MESSAGES;
  nwKicBox->ownerID = nwKicOwner;
  memset(nwKicBox->name, 0, NAMELEN);
  strcpy(nwKicBox->name, nwKicName);
  memset(nwKicBox->senders, 0, sizeof(nwKicBox->senders));
  memset(nwKicBox->receivers, 0, sizeof(nwKicBox->receivers));
  {
    int nwKicHad = qKicGrab();
    init_channel(&(nwKicBox->blockedSenders), "public mb senders");
    init_channel(&(nwKicBox->blockedReceivers), "public mb receivers");
    qKicDrop(nwKicHad);
  }
  acquire_kspinlock(&(nwKicEnv->mailboxHandles.handleslock));
  struct MailboxHandle *nwKicHndl = NULL;
  if (LIST_SIZE(&(nwKicEnv->mailboxHandles.mailbox_handles_list)) < MB_MAX_HANDLES)
    nwKicHndl = allocate_mailbox_handle(nwKicEnv);
  if (nwKicHndl == NULL)
  {
    release_kspinlock(&(nwKicEnv->mailboxHandles.handleslock));
    release_kspinlock(&(nwKicBox->lk));
    release_kspinlock(&boxKicListLk);
    return E_MB_HANDLES_FULL;
  }

  nwKicHndl->mailboxVA = (uint32)nwKicBox;
  nwKicHndl->connectionType = MB_OWNER;
  LIST_INSERT_TAIL(&(nwKicEnv->mailboxHandles.mailbox_handles_list), nwKicHndl);
  pubKicAlive[nwKicIdx] = 1;
  LIST_INSERT_TAIL(&mailbox_list, nwKicBox);
  release_kspinlock(&(nwKicEnv->mailboxHandles.handleslock));
  release_kspinlock(&(nwKicBox->lk));
  release_kspinlock(&boxKicListLk);

  return (int)((uint32)nwKicHndl & 0x7FFFFFFF);
}

int sys_ipc_delete_mailbox(uint32 mailboxHandle)
{
  // TODO: [PROJECT'26.IM#5] IPC#2 - [2] sys_ipc_delete_mailbox
  // Your code is here
  // Comment the following line
  // panic("sys_ipc_delete_mailbox() is not implemented yet...!!");

  struct Mailbox *rmKicBox = NULL;
  int rmKicRes = ipc_get_mailbox(mailboxHandle, &rmKicBox, MB_OWNER);

  if (rmKicRes < 0)
    return rmKicRes;

  return wipeKicPubBox(rmKicBox);
}

int sys_ipc_connect(uint32 ownerID, char *mailboxName, uint8 connectType)
{
  // TODO: [PROJECT'26.IM#5] IPC#2 - [3] sys_ipc_connect
  // Your code is here
  // Comment the following line
  // panic("sys_ipc_connect() is not implemented yet...!!");

  struct Env *cnKicEnv = get_cpu_proc();

  if (cnKicEnv == NULL)
    return E_MB_INV_REQUEST;
  if (connectType != MB_SENDER && connectType != MB_RECEIVER)
    return E_MB_INV_REQUEST;
  char cnKicName[NAMELEN];
  if (takeKicBoxName(mailboxName, cnKicName) < 0)
    return E_MB_INV_REQUEST;
  acquire_kspinlock(&boxKicListLk);
  if (boxKicListLk.name[0] == 0)
    strcpy(boxKicListLk.name, "public mailbox list lk");
  struct Mailbox *cnKicBox = NULL;
  struct Mailbox *cnKicSeekIt = NULL;
  LIST_FOREACH(cnKicSeekIt, &mailbox_list, Mailbox)
  {
    if (cnKicSeekIt->ownerID == ownerID && strcmp(cnKicSeekIt->name, cnKicName) == 0)
    {
      cnKicBox = cnKicSeekIt;
      break;
    }
  }
  if (cnKicBox == NULL)
  {
    release_kspinlock(&boxKicListLk);
    return E_MB_NOT_EXIST;
  }
  if (cnKicBox->ownerID == cnKicEnv->env_id)
  {
    release_kspinlock(&boxKicListLk);
    return E_MB_INV_REQUEST;
  }

  acquire_kspinlock(&(cnKicBox->lk));
  release_kspinlock(&boxKicListLk);
  acquire_kspinlock(&(cnKicEnv->mailboxHandles.handleslock));
  if (hndlKicByBox(cnKicEnv, cnKicBox, 0) != NULL)
  {
    release_kspinlock(&(cnKicEnv->mailboxHandles.handleslock));
    release_kspinlock(&(cnKicBox->lk));
    return E_MB_ENV_CONNECTED;
  }

  for (int cnKicOldSndIt = 0; cnKicOldSndIt < MB_MAX_SENDERS; cnKicOldSndIt++)
  {
    if (cnKicBox->senders[cnKicOldSndIt] == cnKicEnv->env_id)
      cnKicBox->senders[cnKicOldSndIt] = 0;
  }
  for (int cnKicOldRcvIt = 0; cnKicOldRcvIt < MB_MAX_RECEIVERS; cnKicOldRcvIt++)
  {
    if (cnKicBox->receivers[cnKicOldRcvIt] == cnKicEnv->env_id)
      cnKicBox->receivers[cnKicOldRcvIt] = 0;
  }
  if (LIST_SIZE(&(cnKicEnv->mailboxHandles.mailbox_handles_list)) >= MB_MAX_HANDLES)
  {
    release_kspinlock(&(cnKicEnv->mailboxHandles.handleslock));
    release_kspinlock(&(cnKicBox->lk));
    return E_MB_HANDLES_FULL;
  }
  uint32 *cnKicList = (connectType == MB_SENDER) ? cnKicBox->senders : cnKicBox->receivers;
  int cnKicCap = (connectType == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
  int cnKicSpot = -1;
  for (int cnKicSpotIt = 0; cnKicSpotIt < cnKicCap; cnKicSpotIt++)
  {
    if (cnKicList[cnKicSpotIt] == 0)
    {
      cnKicSpot = cnKicSpotIt;
      break;
    }
  }
  if (cnKicSpot < 0)
  {
    release_kspinlock(&(cnKicEnv->mailboxHandles.handleslock));
    release_kspinlock(&(cnKicBox->lk));
    return E_MB_INV_REQUEST;
  }

  struct MailboxHandle *cnKicHndl = allocate_mailbox_handle(cnKicEnv);
  if (cnKicHndl == NULL)
  {
    release_kspinlock(&(cnKicEnv->mailboxHandles.handleslock));
    release_kspinlock(&(cnKicBox->lk));
    return E_MB_HANDLES_FULL;
  }
  cnKicList[cnKicSpot] = cnKicEnv->env_id;
  cnKicHndl->mailboxVA = (uint32)cnKicBox;
  cnKicHndl->connectionType = connectType;
  LIST_INSERT_TAIL(&(cnKicEnv->mailboxHandles.mailbox_handles_list), cnKicHndl);
  release_kspinlock(&(cnKicEnv->mailboxHandles.handleslock));
  release_kspinlock(&(cnKicBox->lk));

  return (int)((uint32)cnKicHndl & 0x7FFFFFFF);
}

int sys_ipc_disconnect(uint32 mailboxHandle)
{
  // TODO: [PROJECT'26.IM#5] IPC#2 - [4] sys_ipc_disconnect
  // Your code is here
  // Comment the following line
  // panic("sys_ipc_disconnect() is not implemented yet...!!");

  struct Env *dcKicEnv = get_cpu_proc();

  if (dcKicEnv == NULL)
    return E_MB_NOT_EXIST;
  acquire_kspinlock(&(dcKicEnv->mailboxHandles.handleslock));
  struct MailboxHandle *dcKicHndl = hndlKicByVal(dcKicEnv, mailboxHandle);
  if (dcKicHndl == NULL)
  {
    release_kspinlock(&(dcKicEnv->mailboxHandles.handleslock));
    return E_MB_NOT_EXIST;
  }
  uint8 dcKicRole = dcKicHndl->connectionType;
  release_kspinlock(&(dcKicEnv->mailboxHandles.handleslock));

  if (dcKicRole == MB_OWNER)
    return E_MB_INV_REQUEST;
  struct Mailbox *dcKicBox = NULL;
  int dcKicRes = ipc_get_mailbox(mailboxHandle, &dcKicBox, dcKicRole);
  if (dcKicRes < 0)
    return dcKicRes;
  int dcKicIdx = pubKicIdx(dcKicBox);
  if (dcKicIdx < 0)
    return E_MB_NOT_EXIST;

  acquire_kspinlock(&(dcKicBox->lk));
  dcKicRes = pubKicMayUse(dcKicBox, dcKicIdx, dcKicEnv, dcKicRole);
  if (dcKicRes == 0)
  {
    uint32 *dcKicList = (dcKicRole == MB_SENDER) ? dcKicBox->senders : dcKicBox->receivers;
    int dcKicCap = (dcKicRole == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
    for (int dcKicIt = 0; dcKicIt < dcKicCap; dcKicIt++)
    {
      if (dcKicList[dcKicIt] == dcKicEnv->env_id)
        dcKicList[dcKicIt] = 0;
    }
    acquire_kspinlock(&(dcKicEnv->mailboxHandles.handleslock));
    struct MailboxHandle *dcKicDropHndl = hndlKicByBox(dcKicEnv, dcKicBox, dcKicRole);
    if (dcKicDropHndl != NULL)
    {
      LIST_REMOVE(&(dcKicEnv->mailboxHandles.mailbox_handles_list), dcKicDropHndl);
      free_mailbox_handle(dcKicEnv, dcKicDropHndl);
    }
    release_kspinlock(&(dcKicEnv->mailboxHandles.handleslock));
  }
  release_kspinlock(&(dcKicBox->lk));
  return dcKicRes;
}

int sys_ipc_broadcast(uint32 destMailboxHandle, struct Message *msg)
{
  // TODO: [PROJECT'26.IM#5] IPC#2 - [7] sys_ipc_broadcast
  // Your code is here
  // Comment the following line
  // panic("sys_ipc_broadcast() is not implemented yet...!!");

  struct Env *bcKicEnv = get_cpu_proc();

  if (bcKicEnv == NULL || !msgKicPtrOk(msg))
    return E_MB_INV_MSG;
  uint32 bcKicFrom = msg->senderID;
  uint32 bcKicTo = msg->receiverID;
  uint8 bcKicKind = msg->type;
  uint16 bcKicLen = 0;
  uint8 bcKicBody[MSG_MAX_SIZE];
  if (bcKicKind < MSG_DATA || bcKicKind > MSG_SHR_MEM)
    return E_MB_INV_MSG;
  if (bcKicKind == MSG_DATA)
  {
    bcKicLen = msg->length;
    if (bcKicLen > MSG_MAX_SIZE)
      return E_MB_INV_MSG;
    memcpy(bcKicBody, msg->data, bcKicLen);
  }
  if (bcKicFrom != bcKicEnv->env_id || bcKicTo != UINT_MAX)
    return E_MB_INV_MSG;

  struct Mailbox *bcKicBox = NULL;
  int bcKicRes = ipc_get_mailbox(destMailboxHandle, &bcKicBox, MB_SENDER);
  if (bcKicRes < 0)
    return bcKicRes;
  int bcKicIdx = pubKicIdx(bcKicBox);
  if (bcKicIdx < 0)
    return E_MB_NOT_EXIST;
  uint32 bcKicIds[MB_MAX_RECEIVERS];
  int bcKicCnt = 0;
  acquire_kspinlock(&(bcKicBox->lk));
  bcKicRes = pubKicMayUse(bcKicBox, bcKicIdx, bcKicEnv, MB_SENDER);
  if (bcKicRes == 0)
  {
    for (int bcKicGatherIt = 0; bcKicGatherIt < MB_MAX_RECEIVERS; bcKicGatherIt++)
    {
      if (bcKicBox->receivers[bcKicGatherIt] != 0)
        bcKicIds[bcKicCnt++] = bcKicBox->receivers[bcKicGatherIt];
    }
  }
  release_kspinlock(&(bcKicBox->lk));
  if (bcKicRes < 0)
    return bcKicRes;

  int bcKicMissed = 0;
  for (int bcKicSendIt = 0; bcKicSendIt < bcKicCnt; bcKicSendIt++)
  {
    struct Env *bcKicPeer = NULL;
    if (envid2env(bcKicIds[bcKicSendIt], &bcKicPeer, 0) < 0 || bcKicPeer == NULL)
      continue;
    acquire_kspinlock(&(bcKicPeer->mailboxHandles.handleslock));
    int bcKicStillOn = (hndlKicByBox(bcKicPeer, bcKicBox, MB_RECEIVER) != NULL);
    release_kspinlock(&(bcKicPeer->mailboxHandles.handleslock));
    if (!bcKicStillOn)
      continue;
    int bcKicPeerSlot = prvKicSlot(bcKicPeer);
    struct Mailbox *bcKicPeerBox = bcKicPeer->myMailBox;
    if (bcKicPeerSlot < 0 || bcKicPeerBox == NULL)
    {
      bcKicMissed++;
      continue;
    }

    struct Message *bcKicCopy = kmalloc(sizeof(struct Message));
    if (bcKicCopy == NULL)
    {
      bcKicMissed++;
      continue;
    }
    memset(bcKicCopy, 0, sizeof(struct Message));
    bcKicCopy->senderID = bcKicFrom;
    bcKicCopy->receiverID = bcKicTo;
    bcKicCopy->type = bcKicKind;
    if (bcKicKind == MSG_DATA)
    {
      memcpy(bcKicCopy->data, bcKicBody, bcKicLen);
      bcKicCopy->length = bcKicLen;
    }
    acquire_kspinlock(&(bcKicPeerBox->lk));
    if (prvKicAlive[bcKicPeerSlot] && bcKicPeer->myMailBox == bcKicPeerBox && bcKicPeerBox->msgsCnt < bcKicPeerBox->msgsMaxCnt)
    {
      LIST_INSERT_TAIL(&(bcKicPeerBox->messages), bcKicCopy);
      bcKicPeerBox->msgsCnt++;
      wakeup_one(&(bcKicPeerBox->blockedReceivers));
      bcKicCopy = NULL;
    }
    release_kspinlock(&(bcKicPeerBox->lk));
    if (bcKicCopy != NULL)
    {
      kfree(bcKicCopy);
      bcKicMissed++;
    }
  }

  return bcKicMissed;
}
