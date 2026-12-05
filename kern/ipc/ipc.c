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

#if defined(__GNUC__)&&(__GNUC__>=9)
#pragma GCC diagnostic ignored "-Waddress-of-packed-member"
#endif

static struct Mailbox gs_prvBoxes_hany[NENV];
static uint8 gs_prvAlive_hany[NENV];
static uint32 gs_prvGen_hany[NENV];

static inline int
prvSlot_hany(struct Env* slotOwner_hany) {
	int slotNo_hany = slotOwner_hany - envs;

	if (slotNo_hany < 0 || slotNo_hany >= NENV) return -1;

	return slotNo_hany;
}

static inline int
msgPtrOk_hany(struct Message* chkMsg_hany) {
	uint32 msgAddr_hany = (uint32)chkMsg_hany;

	return (chkMsg_hany != NULL && msgAddr_hany < USER_TOP && (USER_TOP - msgAddr_hany) >= sizeof(struct Message));
}

static void
tellSndGone_hany(struct Env* goneEnv_hany, struct Env* toldEnv_hany) {
	if (toldEnv_hany == goneEnv_hany) return;
	int toldSlot_hany = prvSlot_hany(toldEnv_hany);
	struct Mailbox* toldBox_hany = toldEnv_hany->myMailBox;
	if (toldSlot_hany < 0 || toldBox_hany == NULL) return;

	struct Message* goneNote_hany = kmalloc(sizeof(struct Message));
	if (goneNote_hany == NULL) return;
	memset(goneNote_hany, 0, sizeof(struct Message));
	goneNote_hany->senderID = goneEnv_hany->env_id;
	goneNote_hany->receiverID = toldEnv_hany->env_id;
	goneNote_hany->type = MSG_SEND_INV_MB;
	goneNote_hany->length = 0;

	acquire_kspinlock(&(toldBox_hany->lk));
	if (gs_prvAlive_hany[toldSlot_hany] && toldEnv_hany->myMailBox == toldBox_hany && toldBox_hany->msgsCnt < toldBox_hany->msgsMaxCnt) {
		LIST_INSERT_TAIL(&(toldBox_hany->messages), goneNote_hany);
		toldBox_hany->msgsCnt++;
		wakeup_one(&(toldBox_hany->blockedReceivers));
		goneNote_hany = NULL;
	}
	release_kspinlock(&(toldBox_hany->lk));

	if (goneNote_hany != NULL) kfree(goneNote_hany);
}

static struct Mailbox gs_pubBoxes_ahmed[MB_MAX_LIST_SIZE];
static uint8 gs_pubAlive_ahmed[MB_MAX_LIST_SIZE];
static uint32 gs_pubGen_ahmed[MB_MAX_LIST_SIZE];
static struct kspinlock gs_boxListLk_ahmed;

static inline int
pubIdx_ahmed( struct Mailbox* idxBox_ahmed )
{
    if( idxBox_ahmed < &(gs_pubBoxes_ahmed[0]) || idxBox_ahmed >= &(gs_pubBoxes_ahmed[MB_MAX_LIST_SIZE]) )
        return -1;
    return idxBox_ahmed - gs_pubBoxes_ahmed;
}

static inline int
qGrab_ahmed( void )
{
    int grabHad_ahmed = holding_kspinlock( &ProcessQueues.qlock );

    if( !grabHad_ahmed ) acquire_kspinlock( &ProcessQueues.qlock );
    return grabHad_ahmed;
}
static inline void
qDrop_ahmed( int dropHad_ahmed )
{
    if( !dropHad_ahmed ) release_kspinlock( &ProcessQueues.qlock );
}

static struct MailboxHandle*
hndlByVal_ahmed( struct Env* valEnv_ahmed, uint32 valNum_ahmed )
{
    uint32 valAddr_ahmed = valNum_ahmed | 0x80000000;
    struct MailboxHandle* valHndlIt_ahmed = NULL;

    LIST_FOREACH( valHndlIt_ahmed, &(valEnv_ahmed->mailboxHandles.mailbox_handles_list), MailboxHandle )
    {
        if( (uint32)valHndlIt_ahmed == valAddr_ahmed )
            return valHndlIt_ahmed;
    }
    return NULL;
}

static struct MailboxHandle*
hndlByBox_ahmed( struct Env* boxEnv_ahmed, struct Mailbox* boxSought_ahmed, int boxRole_ahmed )
{
    struct MailboxHandle* boxHndlIt_ahmed = NULL;

    LIST_FOREACH( boxHndlIt_ahmed, &(boxEnv_ahmed->mailboxHandles.mailbox_handles_list), MailboxHandle )
    {
        if( boxHndlIt_ahmed->mailboxVA == (uint32)boxSought_ahmed && (boxRole_ahmed == 0 || boxHndlIt_ahmed->connectionType == boxRole_ahmed) )
            return boxHndlIt_ahmed;
    }
    return NULL;
}

static int
pubMayUse_ahmed( struct Mailbox* useBox_ahmed, int useIdx_ahmed, struct Env* useEnv_ahmed, uint8 useRole_ahmed )
{
    if( !gs_pubAlive_ahmed[useIdx_ahmed] )
        return E_MB_NOT_EXIST;
    if( useBox_ahmed->ownerID == useEnv_ahmed->env_id )
        return 0;
    uint32* useList_ahmed = (useRole_ahmed == MB_SENDER) ? useBox_ahmed->senders : useBox_ahmed->receivers;
    int useCap_ahmed = (useRole_ahmed == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
    for( int useIt_ahmed = 0; useIt_ahmed < useCap_ahmed; useIt_ahmed++ )
    {
        if( useList_ahmed[useIt_ahmed] == useEnv_ahmed->env_id )
            return 0;
    }
    return E_MB_INV_REQUEST;
}

static int
takeBoxName_ahmed( const char* rawName_ahmed, char* cleanName_ahmed )
{
    uint32 rawAddr_ahmed = (uint32)rawName_ahmed;

    if( rawName_ahmed == NULL || CHECK_IF_KERNEL_ADDRESS( rawAddr_ahmed ) )
        return -1;
    uint32 rawRoom_ahmed = USER_TOP - rawAddr_ahmed;
    uint32 rawCap_ahmed = (rawRoom_ahmed < NAMELEN) ? rawRoom_ahmed : NAMELEN;
    uint32 rawLen_ahmed = strnlen( rawName_ahmed, rawCap_ahmed );
    if( rawLen_ahmed == rawCap_ahmed )
        return -1;
    strncpy( cleanName_ahmed, rawName_ahmed, rawLen_ahmed );
    cleanName_ahmed[rawLen_ahmed] = '\0';
    return 0;
}

static void
tellPubGone_ahmed( uint32 fromId_ahmed, struct Env* hearEnv_ahmed, uint8 noteKind_ahmed )
{
    int hearSlot_ahmed = prvSlot_hany( hearEnv_ahmed );
    struct Mailbox* hearBox_ahmed = hearEnv_ahmed->myMailBox;

    if( hearSlot_ahmed < 0 || hearBox_ahmed == NULL ) return;

    struct Message* pubNote_ahmed = kmalloc( sizeof( struct Message ) );
    if( pubNote_ahmed == NULL ) return;
    memset( pubNote_ahmed, 0, sizeof( struct Message ) );
    pubNote_ahmed->senderID = fromId_ahmed;
    pubNote_ahmed->receiverID = hearEnv_ahmed->env_id;
    pubNote_ahmed->type = noteKind_ahmed;
    pubNote_ahmed->length = 0;

    acquire_kspinlock( &(hearBox_ahmed->lk) );
    if( gs_prvAlive_hany[hearSlot_ahmed] && hearEnv_ahmed->myMailBox == hearBox_ahmed && hearBox_ahmed->msgsCnt < hearBox_ahmed->msgsMaxCnt )
    {
        LIST_INSERT_TAIL( &(hearBox_ahmed->messages), pubNote_ahmed );
        hearBox_ahmed->msgsCnt++;
        int noteHad_ahmed = qGrab_ahmed();
        wakeup_one( &(hearBox_ahmed->blockedReceivers) );
        qDrop_ahmed( noteHad_ahmed );
        pubNote_ahmed = NULL;
    }
    release_kspinlock( &(hearBox_ahmed->lk) );

    if( pubNote_ahmed != NULL ) kfree( pubNote_ahmed );
}

static int
wipePubBox_ahmed( struct Mailbox* wipeBox_ahmed )
{
    int wipeIdx_ahmed = pubIdx_ahmed( wipeBox_ahmed );

    if( wipeIdx_ahmed < 0 )
        return E_MB_NOT_EXIST;

    acquire_kspinlock( &gs_boxListLk_ahmed );
    acquire_kspinlock( &(wipeBox_ahmed->lk) );
    if( !gs_pubAlive_ahmed[wipeIdx_ahmed] )
    {
        release_kspinlock( &(wipeBox_ahmed->lk) );
        release_kspinlock( &gs_boxListLk_ahmed );
        return E_MB_NOT_EXIST;
    }
    gs_pubAlive_ahmed[wipeIdx_ahmed] = 0;
    gs_pubGen_ahmed[wipeIdx_ahmed]++;
    LIST_REMOVE( &mailbox_list, wipeBox_ahmed );
    release_kspinlock( &gs_boxListLk_ahmed );
    uint32 wipeOwner_ahmed = wipeBox_ahmed->ownerID;
    uint32 peerIds_ahmed[1 + MB_MAX_SENDERS + MB_MAX_RECEIVERS];
    uint8 peerRoles_ahmed[1 + MB_MAX_SENDERS + MB_MAX_RECEIVERS];
    int peerCnt_ahmed = 0;
    if( wipeOwner_ahmed != 0 )
    {
        peerIds_ahmed[peerCnt_ahmed] = wipeOwner_ahmed; peerRoles_ahmed[peerCnt_ahmed] = MB_OWNER; peerCnt_ahmed++;
    }
    for( int wipeSndIt_ahmed = 0; wipeSndIt_ahmed < MB_MAX_SENDERS; wipeSndIt_ahmed++ )
    {
        if( wipeBox_ahmed->senders[wipeSndIt_ahmed] != 0 )
        {
        peerIds_ahmed[peerCnt_ahmed] = wipeBox_ahmed->senders[wipeSndIt_ahmed]; peerRoles_ahmed[peerCnt_ahmed] = MB_SENDER; peerCnt_ahmed++; }
    }
    for( int wipeRcvIt_ahmed = 0; wipeRcvIt_ahmed < MB_MAX_RECEIVERS; wipeRcvIt_ahmed++ )
    {
        if( wipeBox_ahmed->receivers[wipeRcvIt_ahmed] != 0 )
        {
        peerIds_ahmed[peerCnt_ahmed] = wipeBox_ahmed->receivers[wipeRcvIt_ahmed]; peerRoles_ahmed[peerCnt_ahmed] = MB_RECEIVER; peerCnt_ahmed++; }
    }

    struct Message* wipeMsg_ahmed;
    while( (wipeMsg_ahmed = LIST_FIRST( &(wipeBox_ahmed->messages) )) != NULL )
    {
        LIST_REMOVE( &(wipeBox_ahmed->messages), wipeMsg_ahmed );
        kfree( wipeMsg_ahmed );
    }
    struct Env_Queue parkSnd_ahmed, parkRcv_ahmed;
    init_queue( &parkSnd_ahmed );
    init_queue( &parkRcv_ahmed );
    {
        int wipeHad_ahmed = qGrab_ahmed();
        struct Env* movedEnv_ahmed;
        while( (movedEnv_ahmed = dequeue( &(wipeBox_ahmed->blockedSenders.queue) )) != NULL )
            enqueue( &parkSnd_ahmed, movedEnv_ahmed );
        while( (movedEnv_ahmed = dequeue( &(wipeBox_ahmed->blockedReceivers.queue) )) != NULL )
            enqueue( &parkRcv_ahmed, movedEnv_ahmed );
        qDrop_ahmed( wipeHad_ahmed );
    }
    memset( wipeBox_ahmed->senders, 0, sizeof( wipeBox_ahmed->senders ) );
    memset( wipeBox_ahmed->receivers, 0, sizeof( wipeBox_ahmed->receivers ) );
    memset( wipeBox_ahmed->name, 0, NAMELEN );
    wipeBox_ahmed->ownerID = 0;
    wipeBox_ahmed->msgsCnt = 0;
    wipeBox_ahmed->msgsMaxCnt = 0;

    for( int peerIt_ahmed = 0; peerIt_ahmed < peerCnt_ahmed; peerIt_ahmed++ )
    {
        struct Env* peerEnv_ahmed = NULL;
        if( envid2env( peerIds_ahmed[peerIt_ahmed], &peerEnv_ahmed, 0 ) < 0 || peerEnv_ahmed == NULL )
            continue;
        acquire_kspinlock( &(peerEnv_ahmed->mailboxHandles.handleslock) );
        struct MailboxHandle* peerHndl_ahmed = hndlByBox_ahmed( peerEnv_ahmed, wipeBox_ahmed, peerRoles_ahmed[peerIt_ahmed] );
        if( peerHndl_ahmed != NULL )
        {
            LIST_REMOVE( &(peerEnv_ahmed->mailboxHandles.mailbox_handles_list), peerHndl_ahmed );
            free_mailbox_handle( peerEnv_ahmed, peerHndl_ahmed );
        }
        release_kspinlock( &(peerEnv_ahmed->mailboxHandles.handleslock) );
    }
    release_kspinlock( &(wipeBox_ahmed->lk) );

    struct Env* wakeEnv_ahmed;
    while( (wakeEnv_ahmed = dequeue( &parkSnd_ahmed )) != NULL )
    {
        tellPubGone_ahmed( wipeOwner_ahmed, wakeEnv_ahmed, MSG_SEND_INV_MB );
        int sndWakeHad_ahmed = qGrab_ahmed();
        sched_insert_ready( wakeEnv_ahmed );
        qDrop_ahmed( sndWakeHad_ahmed );
    }
    while( (wakeEnv_ahmed = dequeue( &parkRcv_ahmed )) != NULL )
    {
        tellPubGone_ahmed( wipeOwner_ahmed, wakeEnv_ahmed, MSG_RCV_INV_MB );
        int rcvWakeHad_ahmed = qGrab_ahmed();
        sched_insert_ready( wakeEnv_ahmed );
        qDrop_ahmed( rcvWakeHad_ahmed );
    }
    return 0;
}


//==================================================================================//
//============================== GIVEN FUNCTIONS ===================================//
//==================================================================================//
/******************************************************************************/
//TODO: [PROJECT'26.IM#5] IPC#2 - [0] GIVEN FUNCTIONS
//=============================
// [1] Allocate MailboxHandle:
//=============================
//Allocate MailboxHandle object from the local storage of the given env
//Return:
//	a) if found: new MailboxHandle object
//	b) else: NULL
struct MailboxHandle* allocate_mailbox_handle(struct Env* e)
{
	struct MailboxHandle* handle = LIST_FIRST(&(e->__fmbhl__));
	if (handle == NULL) return NULL;
	LIST_REMOVE(&(e->__fmbhl__), handle);
	return handle;
}
//===========================
// [2] Free MailboxHandle:
//===========================
//Free MailboxHandle object by adding it to the local storage of the given env
void free_mailbox_handle(struct Env* e, struct MailboxHandle* mailboxHandle)
{
	if (mailboxHandle == NULL) return ;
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
	//TODO: [PROJECT'26.IM#4] IPC#1 - [2] ipc_create_env_mailbox
	//Your code is here
	//Comment the following line
	//warn("Not Implemented Yet!");

	//Note: this function already called in initialize_environment(...)

	int crSlot_hany = (e == NULL) ? -1 : prvSlot_hany(e);

	if (crSlot_hany < 0 || mailboxSize == 0 || mailboxSize > MB_MAX_MESSAGES)
		return E_MB_INV_REQUEST;
	struct Mailbox* crBox_hany = &(gs_prvBoxes_hany[crSlot_hany]);
	acquire_kspinlock(&(crBox_hany->lk));
	{
		if (crBox_hany->lk.name[0] == 0)
			strcpy(crBox_hany->lk.name, "private mailbox lk");

		if (gs_prvAlive_hany[crSlot_hany]) {
			if (e->myMailBox == crBox_hany) {
				release_kspinlock(&(crBox_hany->lk));
				return 0;
			}
			if (e->myMailBox != NULL) {
				release_kspinlock(&(crBox_hany->lk));
				return E_MB_INV_REQUEST;
			}
			gs_prvAlive_hany[crSlot_hany] = 0;
			gs_prvGen_hany[crSlot_hany]++;
			struct Message* staleMsg_hany;
			while ((staleMsg_hany = LIST_FIRST(&(crBox_hany->messages))) != NULL) {
				LIST_REMOVE(&(crBox_hany->messages), staleMsg_hany);
				kfree(staleMsg_hany);
			}
			wakeup_all(&(crBox_hany->blockedSenders));
		}
		LIST_INIT(&(crBox_hany->messages));
		crBox_hany->msgsCnt = 0;
		crBox_hany->msgsMaxCnt = mailboxSize;
		crBox_hany->ownerID = 0;
		memset(crBox_hany->name, 0, NAMELEN);
		memset(crBox_hany->senders, 0, sizeof(crBox_hany->senders));
		memset(crBox_hany->receivers, 0, sizeof(crBox_hany->receivers));
		int crHadQ_hany = holding_kspinlock(&ProcessQueues.qlock);
		if (!crHadQ_hany) acquire_kspinlock(&ProcessQueues.qlock);
		init_channel(&(crBox_hany->blockedSenders), "private mb senders");
		init_channel(&(crBox_hany->blockedReceivers), "private mb receivers");
		if (!crHadQ_hany) release_kspinlock(&ProcessQueues.qlock);

		gs_prvAlive_hany[crSlot_hany] = 1;
		e->myMailBox = crBox_hany;
	}
	release_kspinlock(&(crBox_hany->lk));
	return 0;
}
int ipc_delete_env_mailbox(struct Env *e)
{
	//TODO: [PROJECT'26.IM#4] IPC#1 - [3] ipc_delete_env_mailbox
	//Your code is here
	//Comment the following line
	//panic("ipc_delete_env_mailbox() is not implemented yet...!!");

	int dlSlot_hany = (e == NULL) ? -1 : prvSlot_hany(e);

	if (dlSlot_hany < 0)
		return E_MB_INV_REQUEST;
	struct Mailbox* dlBox_hany = e->myMailBox;
	if (dlBox_hany == NULL)
		return E_MB_NOT_EXIST;
	acquire_kspinlock(&(dlBox_hany->lk));
	if (!gs_prvAlive_hany[dlSlot_hany] || e->myMailBox != dlBox_hany) {
		release_kspinlock(&(dlBox_hany->lk));
		return E_MB_NOT_EXIST;
	}
	gs_prvAlive_hany[dlSlot_hany] = 0;
	gs_prvGen_hany[dlSlot_hany]++;
	struct Message* dlMsg_hany;
	while ((dlMsg_hany = LIST_FIRST(&(dlBox_hany->messages))) != NULL) {
		LIST_REMOVE(&(dlBox_hany->messages), dlMsg_hany);
		kfree(dlMsg_hany);
	}
	dlBox_hany->msgsCnt = 0;

	struct Env_Queue dlParked_hany;
	init_queue(&dlParked_hany);
	{
		int dlHadQ_hany = holding_kspinlock(&ProcessQueues.qlock);
		if (!dlHadQ_hany) acquire_kspinlock(&ProcessQueues.qlock);
		struct Env* dlMover_hany;
		while ((dlMover_hany = dequeue(&(dlBox_hany->blockedSenders.queue))) != NULL)
			enqueue(&dlParked_hany, dlMover_hany);
		if (!dlHadQ_hany) release_kspinlock(&ProcessQueues.qlock);
	}
	dlBox_hany->ownerID = 0;
	memset(dlBox_hany->name, 0, NAMELEN);
	dlBox_hany->msgsMaxCnt = 0;
	memset(dlBox_hany->senders, 0, sizeof(dlBox_hany->senders));
	memset(dlBox_hany->receivers, 0, sizeof(dlBox_hany->receivers));
	e->myMailBox = NULL;
	release_kspinlock(&(dlBox_hany->lk));
	{
		struct Env* dlWakee_hany;
		while ((dlWakee_hany = dequeue(&dlParked_hany)) != NULL) {
			tellSndGone_hany(e, dlWakee_hany);

			int dlWakeHadQ_hany = holding_kspinlock(&ProcessQueues.qlock);
			if (!dlWakeHadQ_hany) acquire_kspinlock(&ProcessQueues.qlock);
			sched_insert_ready(dlWakee_hany);
			if (!dlWakeHadQ_hany) release_kspinlock(&ProcessQueues.qlock);
		}
	}

	return 0;
}

int wipeEnvBoxes_ahmedB( struct Env* quitEnv_ahmedB )
{
    if( quitEnv_ahmedB == NULL )
        return E_MB_INV_REQUEST;

    struct Mailbox* ownBoxes_ahmedB[MB_MAX_HANDLES];
    int ownCnt_ahmedB = 0;
    acquire_kspinlock( &(quitEnv_ahmedB->mailboxHandles.handleslock) );
    {
        struct MailboxHandle* ownHndlIt_ahmedB = NULL;
        LIST_FOREACH( ownHndlIt_ahmedB, &(quitEnv_ahmedB->mailboxHandles.mailbox_handles_list), MailboxHandle )
        {
            if( ownHndlIt_ahmedB->connectionType == MB_OWNER && ownCnt_ahmedB < MB_MAX_HANDLES )
                ownBoxes_ahmedB[ownCnt_ahmedB++] = (struct Mailbox*)(ownHndlIt_ahmedB->mailboxVA);
        }
    }
    release_kspinlock( &(quitEnv_ahmedB->mailboxHandles.handleslock) );

    for( int ownIt_ahmedB = 0; ownIt_ahmedB < ownCnt_ahmedB; ownIt_ahmedB++ )
    {
        wipePubBox_ahmed( ownBoxes_ahmedB[ownIt_ahmedB] );
    }
    return 0;
}
int ipc_get_mailbox(uint32 mailboxHandle, struct Mailbox **mb, uint8 connectType)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [5] ipc_get_mailbox
	//Your code is here
	//Comment the following line
	//panic("ipc_get_mailbox() is not implemented yet...!!");

	/* Get a pointer to the mailbox object using the info from the given handle
	 * "mb" is a return param (passed by reference)
	 */

    struct Env* gmEnv_ahmed = get_cpu_proc();

    if( gmEnv_ahmed == NULL || mb == NULL )
        return E_MB_NOT_EXIST;
    acquire_kspinlock( &(gmEnv_ahmed->mailboxHandles.handleslock) );
    struct MailboxHandle* gmHndl_ahmed = hndlByVal_ahmed( gmEnv_ahmed, mailboxHandle );
    if( gmHndl_ahmed == NULL )
    {
        release_kspinlock( &(gmEnv_ahmed->mailboxHandles.handleslock) );
        return E_MB_NOT_EXIST;
    }
    uint32 gmBoxVA_ahmed = gmHndl_ahmed->mailboxVA;
    uint8 gmRole_ahmed = gmHndl_ahmed->connectionType;
    release_kspinlock( &(gmEnv_ahmed->mailboxHandles.handleslock) );

    struct Mailbox* gmBox_ahmed = (struct Mailbox*)gmBoxVA_ahmed;
    int gmIdx_ahmed = pubIdx_ahmed( gmBox_ahmed );
    if( gmIdx_ahmed < 0 )
        return E_MB_NOT_EXIST;
    int gmRes_ahmed = 0;
    acquire_kspinlock( &(gmBox_ahmed->lk) );
    if( !gs_pubAlive_ahmed[gmIdx_ahmed] )
    {
        gmRes_ahmed = E_MB_NOT_EXIST;
    }
    else if( connectType == MB_OWNER )
    {
        if( gmRole_ahmed != MB_OWNER || gmBox_ahmed->ownerID != gmEnv_ahmed->env_id )
            gmRes_ahmed = E_MB_INV_OWNER;
    }
    else if( connectType == MB_SENDER || connectType == MB_RECEIVER )
    {
        if( gmRole_ahmed == MB_OWNER )
        {
            if( gmBox_ahmed->ownerID != gmEnv_ahmed->env_id )
                gmRes_ahmed = E_MB_INV_OWNER;
        }
        else if( gmRole_ahmed != connectType )
        {
            gmRes_ahmed = E_MB_INV_REQUEST;
        }
        else
        {
            gmRes_ahmed = pubMayUse_ahmed( gmBox_ahmed, gmIdx_ahmed, gmEnv_ahmed, connectType );
        }
    }
    else
    {
        gmRes_ahmed = E_MB_INV_REQUEST;
    }
    release_kspinlock( &(gmBox_ahmed->lk) );

    if( gmRes_ahmed == 0 )
        *mb = gmBox_ahmed;
    return gmRes_ahmed;
}

/*************************/
/*Kernel IPC System Calls*/
/*************************/
int sys_ipc_send(uint32 destMailboxHandle, struct Message *msg)
{
	//TODO: [PROJECT'26.IM#4] IPC#1 - [5] sys_ipc_send
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_send() is not implemented yet...!!");

	struct Env* txEnv_hany = get_cpu_proc();

	if (txEnv_hany == NULL || !msgPtrOk_hany(msg))
		return E_MB_INV_MSG;

	uint32 txFrom_hany = msg->senderID;
	uint32 txTo_hany = msg->receiverID;
	uint8 txKind_hany = msg->type;
	uint16 txLen_hany = 0;
	if (txKind_hany < MSG_DATA || txKind_hany > MSG_SHR_MEM)
		return E_MB_INV_MSG;
	if (txKind_hany == MSG_DATA) {
		txLen_hany = msg->length;
		if (txLen_hany > MSG_MAX_SIZE)
			return E_MB_INV_MSG;
	}
	if (txFrom_hany != txEnv_hany->env_id)
		return E_MB_INV_MSG;

	struct Mailbox* txBox_hany = NULL;
	struct Env* txDest_hany = NULL;
	int txSlot_hany = -1;
	if (destMailboxHandle == 0) {
		if (txTo_hany == 0 || envid2env(txTo_hany, &txDest_hany, 0) < 0 || txDest_hany == NULL)
			return E_MB_NOT_EXIST;
		txSlot_hany = prvSlot_hany(txDest_hany);
		txBox_hany = txDest_hany->myMailBox;
		if (txSlot_hany < 0 || txBox_hany == NULL)
			return E_MB_NOT_EXIST;
	}
	else {
		int txBoxRes_hany = ipc_get_mailbox(destMailboxHandle, &txBox_hany, MB_SENDER);
		if (txBoxRes_hany < 0)
			return txBoxRes_hany;
		if (txBox_hany == NULL)
			return E_MB_NOT_EXIST;
	}
	struct Message* txCopy_hany = kmalloc(sizeof(struct Message));
	if (txCopy_hany == NULL)
		return E_NO_MEM;
	memset(txCopy_hany, 0, sizeof(struct Message));
	txCopy_hany->senderID = txFrom_hany;
	txCopy_hany->receiverID = txTo_hany;
	txCopy_hany->type = txKind_hany;
	if (txKind_hany == MSG_DATA) {
		memcpy(txCopy_hany->data, msg->data, txLen_hany);
		txCopy_hany->length = txLen_hany;
	}
	else {
		txCopy_hany->length = 0;
	}

	acquire_kspinlock(&(txBox_hany->lk));
	uint32 txGen_hany = 0;
	int txPubIdx_hany = -1;
	if (txSlot_hany >= 0) {
		if (!gs_prvAlive_hany[txSlot_hany] || txDest_hany->myMailBox != txBox_hany) {
			release_kspinlock(&(txBox_hany->lk));
			kfree(txCopy_hany);
			return E_MB_NOT_EXIST;
		}
		txGen_hany = gs_prvGen_hany[txSlot_hany];
	}
	else {
		txPubIdx_hany = pubIdx_ahmed(txBox_hany);
		int txAccess_hany = (txPubIdx_hany < 0) ? E_MB_NOT_EXIST : pubMayUse_ahmed(txBox_hany, txPubIdx_hany, txEnv_hany, MB_SENDER);
		if (txAccess_hany < 0) {
			release_kspinlock(&(txBox_hany->lk));
			kfree(txCopy_hany);
			return txAccess_hany;
		}
		txGen_hany = gs_pubGen_ahmed[txPubIdx_hany];
	}

	while (txBox_hany->msgsCnt >= txBox_hany->msgsMaxCnt) {
		sleep(&(txBox_hany->blockedSenders), &(txBox_hany->lk));
		if (txSlot_hany >= 0 && (!gs_prvAlive_hany[txSlot_hany] || gs_prvGen_hany[txSlot_hany] != txGen_hany)) {
			release_kspinlock(&(txBox_hany->lk));
			kfree(txCopy_hany);
			return E_MB_NOT_EXIST;
		}
		if (txSlot_hany < 0 && (!gs_pubAlive_ahmed[txPubIdx_hany] || gs_pubGen_ahmed[txPubIdx_hany] != txGen_hany)) {
			release_kspinlock(&(txBox_hany->lk));
			kfree(txCopy_hany);
			return E_MB_NOT_EXIST;
		}
	}

	LIST_INSERT_TAIL(&(txBox_hany->messages), txCopy_hany);
	txBox_hany->msgsCnt++;
	wakeup_one(&(txBox_hany->blockedReceivers));
	release_kspinlock(&(txBox_hany->lk));

	return 0;
}
int sys_ipc_receive(uint32 srcMailboxHandle, struct Message *msg)
{
	//TODO: [PROJECT'26.IM#4] IPC#1 - [7] sys_ipc_receive
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_receive() is not implemented yet...!!");

	struct Env* rxEnv_hany = get_cpu_proc();

	if (rxEnv_hany == NULL || !msgPtrOk_hany(msg))
		return E_MB_INV_MSG;

	uint32 rxTo_hany = msg->receiverID;
	uint32 rxWant_hany = msg->length;
	if (rxWant_hany > MSG_MAX_SIZE)
		return E_MB_INV_MSG;
	if (rxTo_hany != rxEnv_hany->env_id && rxTo_hany != UINT_MAX)
		return E_MB_INV_MSG;
	struct Mailbox* rxBox_hany = NULL;
	int rxSlot_hany = -1;
	if (srcMailboxHandle == 0) {
		rxSlot_hany = prvSlot_hany(rxEnv_hany);
		rxBox_hany = rxEnv_hany->myMailBox;
		if (rxSlot_hany < 0 || rxBox_hany == NULL)
			return E_MB_NOT_EXIST;
	}
	else {
		int rxBoxRes_hany = ipc_get_mailbox(srcMailboxHandle, &rxBox_hany, MB_RECEIVER);
		if (rxBoxRes_hany < 0)
			return rxBoxRes_hany;
		if (rxBox_hany == NULL)
			return E_MB_NOT_EXIST;
	}

	acquire_kspinlock(&(rxBox_hany->lk));
	uint32 rxGen_hany = 0;
	int rxPubIdx_hany = -1;
	if (rxSlot_hany >= 0) {
		if (!gs_prvAlive_hany[rxSlot_hany] || rxEnv_hany->myMailBox != rxBox_hany) {
			release_kspinlock(&(rxBox_hany->lk));
			return E_MB_NOT_EXIST;
		}
		rxGen_hany = gs_prvGen_hany[rxSlot_hany];
	}
	else {
		rxPubIdx_hany = pubIdx_ahmed(rxBox_hany);
		int rxAccess_hany = (rxPubIdx_hany < 0) ? E_MB_NOT_EXIST : pubMayUse_ahmed(rxBox_hany, rxPubIdx_hany, rxEnv_hany, MB_RECEIVER);
		if (rxAccess_hany < 0) {
			release_kspinlock(&(rxBox_hany->lk));
			return rxAccess_hany;
		}
		rxGen_hany = gs_pubGen_ahmed[rxPubIdx_hany];
	}
	while (rxBox_hany->msgsCnt == 0 || LIST_FIRST(&(rxBox_hany->messages)) == NULL) {
		sleep(&(rxBox_hany->blockedReceivers), &(rxBox_hany->lk));
		if (rxSlot_hany >= 0 && (!gs_prvAlive_hany[rxSlot_hany] || gs_prvGen_hany[rxSlot_hany] != rxGen_hany)) {
			release_kspinlock(&(rxBox_hany->lk));
			return E_MB_NOT_EXIST;
		}
		if (rxSlot_hany < 0 && (!gs_pubAlive_ahmed[rxPubIdx_hany] || gs_pubGen_ahmed[rxPubIdx_hany] != rxGen_hany)) {
			release_kspinlock(&(rxBox_hany->lk));
			return E_MB_NOT_EXIST;
		}
	}

	struct Message* rxMsg_hany = LIST_FIRST(&(rxBox_hany->messages));
	LIST_REMOVE(&(rxBox_hany->messages), rxMsg_hany);
	rxBox_hany->msgsCnt--;

	wakeup_one(&(rxBox_hany->blockedSenders));
	if (rxBox_hany->msgsCnt == 0)
		wakeup_all(&(rxBox_hany->blockedSenders));
	release_kspinlock(&(rxBox_hany->lk));
	msg->senderID = rxMsg_hany->senderID;
	msg->receiverID = rxMsg_hany->receiverID;
	msg->type = rxMsg_hany->type;
	if (rxMsg_hany->type == MSG_DATA) {
		uint32 rxCopyLen_hany = (rxMsg_hany->length < rxWant_hany) ? rxMsg_hany->length : rxWant_hany;
		if (rxCopyLen_hany > 0)
			memcpy(msg->data, rxMsg_hany->data, rxCopyLen_hany);
		if (rxWant_hany > rxCopyLen_hany)
			memset(msg->data + rxCopyLen_hany, 0, rxWant_hany - rxCopyLen_hany);
		msg->length = rxMsg_hany->length;
	}
	else {
		msg->length = 0;
	}

	kfree(rxMsg_hany);

	return 0;
}
int sys_ipc_create_mailbox(char *mailboxName)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [1] sys_ipc_create_mailbox
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_create_mailbox() is not implemented yet...!!");

    struct Env* nwEnv_ahmed = get_cpu_proc();

    if( nwEnv_ahmed == NULL )
        return E_MB_INV_REQUEST;
    char nwName_ahmed[NAMELEN];
    if( takeBoxName_ahmed( mailboxName, nwName_ahmed ) < 0 )
        return E_MB_INV_REQUEST;
    uint32 nwOwner_ahmed = nwEnv_ahmed->env_id;
    acquire_kspinlock( &gs_boxListLk_ahmed );
    if( gs_boxListLk_ahmed.name[0] == 0 )
        strcpy( gs_boxListLk_ahmed.name, "public mailbox list lk" );

    struct Mailbox* nwDupIt_ahmed = NULL;
    LIST_FOREACH( nwDupIt_ahmed, &mailbox_list, Mailbox )
    {
        if( nwDupIt_ahmed->ownerID == nwOwner_ahmed && strcmp( nwDupIt_ahmed->name, nwName_ahmed ) == 0 )
        {
            release_kspinlock( &gs_boxListLk_ahmed );
            return E_MB_EXIST;
        }
    }
    if( LIST_SIZE( &mailbox_list ) >= MB_MAX_LIST_SIZE )
    {
        release_kspinlock( &gs_boxListLk_ahmed );
        return E_MB_LIST_FULL;
    }
    acquire_kspinlock( &(nwEnv_ahmed->mailboxHandles.handleslock) );
    int nwNoRoom_ahmed = (LIST_SIZE( &(nwEnv_ahmed->mailboxHandles.mailbox_handles_list) ) >= MB_MAX_HANDLES);
    release_kspinlock( &(nwEnv_ahmed->mailboxHandles.handleslock) );
    if( nwNoRoom_ahmed )
    {
        release_kspinlock( &gs_boxListLk_ahmed );
        return E_MB_HANDLES_FULL;
    }

    int nwIdx_ahmed = -1;
    for( int nwSeekIt_ahmed = 0; nwSeekIt_ahmed < MB_MAX_LIST_SIZE; nwSeekIt_ahmed++ )
    {
        if( !gs_pubAlive_ahmed[nwSeekIt_ahmed] )
        {
        nwIdx_ahmed = nwSeekIt_ahmed; break; }
    }
    if( nwIdx_ahmed < 0 )
    {
        release_kspinlock( &gs_boxListLk_ahmed );
        return E_NO_MEM;
    }
    struct Mailbox* nwBox_ahmed = &(gs_pubBoxes_ahmed[nwIdx_ahmed]);
    acquire_kspinlock( &(nwBox_ahmed->lk) );
    if( nwBox_ahmed->lk.name[0] == 0 )
        strcpy( nwBox_ahmed->lk.name, "public mailbox lk" );
    LIST_INIT( &(nwBox_ahmed->messages) );
    nwBox_ahmed->msgsCnt = 0;
    nwBox_ahmed->msgsMaxCnt = MB_MAX_MESSAGES;
    nwBox_ahmed->ownerID = nwOwner_ahmed;
    memset( nwBox_ahmed->name, 0, NAMELEN );
    strcpy( nwBox_ahmed->name, nwName_ahmed );
    memset( nwBox_ahmed->senders, 0, sizeof( nwBox_ahmed->senders ) );
    memset( nwBox_ahmed->receivers, 0, sizeof( nwBox_ahmed->receivers ) );
    {
        int nwHad_ahmed = qGrab_ahmed();
        init_channel( &(nwBox_ahmed->blockedSenders), "public mb senders" );
        init_channel( &(nwBox_ahmed->blockedReceivers), "public mb receivers" );
        qDrop_ahmed( nwHad_ahmed );
    }
    acquire_kspinlock( &(nwEnv_ahmed->mailboxHandles.handleslock) );
    struct MailboxHandle* nwHndl_ahmed = NULL;
    if( LIST_SIZE( &(nwEnv_ahmed->mailboxHandles.mailbox_handles_list) ) < MB_MAX_HANDLES )
        nwHndl_ahmed = allocate_mailbox_handle( nwEnv_ahmed );
    if( nwHndl_ahmed == NULL )
    {
        release_kspinlock( &(nwEnv_ahmed->mailboxHandles.handleslock) );
        release_kspinlock( &(nwBox_ahmed->lk) );
        release_kspinlock( &gs_boxListLk_ahmed );
        return E_MB_HANDLES_FULL;
    }

    nwHndl_ahmed->mailboxVA = (uint32)nwBox_ahmed;
    nwHndl_ahmed->connectionType = MB_OWNER;
    LIST_INSERT_TAIL( &(nwEnv_ahmed->mailboxHandles.mailbox_handles_list), nwHndl_ahmed );
    gs_pubAlive_ahmed[nwIdx_ahmed] = 1;
    LIST_INSERT_TAIL( &mailbox_list, nwBox_ahmed );
    release_kspinlock( &(nwEnv_ahmed->mailboxHandles.handleslock) );
    release_kspinlock( &(nwBox_ahmed->lk) );
    release_kspinlock( &gs_boxListLk_ahmed );

    return (int)((uint32)nwHndl_ahmed & 0x7FFFFFFF);
}

int sys_ipc_delete_mailbox(uint32 mailboxHandle)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [2] sys_ipc_delete_mailbox
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_delete_mailbox() is not implemented yet...!!");

    struct Mailbox* rmBox_ahmed = NULL;
    int rmRes_ahmed = ipc_get_mailbox( mailboxHandle, &rmBox_ahmed, MB_OWNER );

    if( rmRes_ahmed < 0 )
        return rmRes_ahmed;

    return wipePubBox_ahmed( rmBox_ahmed );
}

int sys_ipc_connect(uint32 ownerID, char *mailboxName, uint8 connectType)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [3] sys_ipc_connect
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_connect() is not implemented yet...!!");

    struct Env* cnEnv_ahmed = get_cpu_proc();

    if( cnEnv_ahmed == NULL )
        return E_MB_INV_REQUEST;
    if( connectType != MB_SENDER && connectType != MB_RECEIVER )
        return E_MB_INV_REQUEST;
    char cnName_ahmed[NAMELEN];
    if( takeBoxName_ahmed( mailboxName, cnName_ahmed ) < 0 )
        return E_MB_INV_REQUEST;
    acquire_kspinlock( &gs_boxListLk_ahmed );
    if( gs_boxListLk_ahmed.name[0] == 0 )
        strcpy( gs_boxListLk_ahmed.name, "public mailbox list lk" );
    struct Mailbox* cnBox_ahmed = NULL;
    struct Mailbox* cnSeekIt_ahmed = NULL;
    LIST_FOREACH( cnSeekIt_ahmed, &mailbox_list, Mailbox )
    {
        if( cnSeekIt_ahmed->ownerID == ownerID && strcmp( cnSeekIt_ahmed->name, cnName_ahmed ) == 0 )
        {
            cnBox_ahmed = cnSeekIt_ahmed;
            break;
        }
    }
    if( cnBox_ahmed == NULL )
    {
        release_kspinlock( &gs_boxListLk_ahmed );
        return E_MB_NOT_EXIST;
    }
    if( cnBox_ahmed->ownerID == cnEnv_ahmed->env_id )
    {
        release_kspinlock( &gs_boxListLk_ahmed );
        return E_MB_INV_REQUEST;
    }

    acquire_kspinlock( &(cnBox_ahmed->lk) );
    release_kspinlock( &gs_boxListLk_ahmed );
    acquire_kspinlock( &(cnEnv_ahmed->mailboxHandles.handleslock) );
    if( hndlByBox_ahmed( cnEnv_ahmed, cnBox_ahmed, 0 ) != NULL )
    {
        release_kspinlock( &(cnEnv_ahmed->mailboxHandles.handleslock) );
        release_kspinlock( &(cnBox_ahmed->lk) );
        return E_MB_ENV_CONNECTED;
    }

    for( int cnOldSndIt_ahmed = 0; cnOldSndIt_ahmed < MB_MAX_SENDERS; cnOldSndIt_ahmed++ )
    {
        if( cnBox_ahmed->senders[cnOldSndIt_ahmed] == cnEnv_ahmed->env_id ) cnBox_ahmed->senders[cnOldSndIt_ahmed] = 0;
    }
    for( int cnOldRcvIt_ahmed = 0; cnOldRcvIt_ahmed < MB_MAX_RECEIVERS; cnOldRcvIt_ahmed++ )
    {
        if( cnBox_ahmed->receivers[cnOldRcvIt_ahmed] == cnEnv_ahmed->env_id ) cnBox_ahmed->receivers[cnOldRcvIt_ahmed] = 0;
    }
    if( LIST_SIZE( &(cnEnv_ahmed->mailboxHandles.mailbox_handles_list) ) >= MB_MAX_HANDLES )
    {
        release_kspinlock( &(cnEnv_ahmed->mailboxHandles.handleslock) );
        release_kspinlock( &(cnBox_ahmed->lk) );
        return E_MB_HANDLES_FULL;
    }
    uint32* cnList_ahmed = (connectType == MB_SENDER) ? cnBox_ahmed->senders : cnBox_ahmed->receivers;
    int cnCap_ahmed = (connectType == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
    int cnSpot_ahmed = -1;
    for( int cnSpotIt_ahmed = 0; cnSpotIt_ahmed < cnCap_ahmed; cnSpotIt_ahmed++ )
    {
        if( cnList_ahmed[cnSpotIt_ahmed] == 0 )
        {
        cnSpot_ahmed = cnSpotIt_ahmed; break; }
    }
    if( cnSpot_ahmed < 0 )
    {
        release_kspinlock( &(cnEnv_ahmed->mailboxHandles.handleslock) );
        release_kspinlock( &(cnBox_ahmed->lk) );
        return E_MB_INV_REQUEST;
    }

    struct MailboxHandle* cnHndl_ahmed = allocate_mailbox_handle( cnEnv_ahmed );
    if( cnHndl_ahmed == NULL )
    {
        release_kspinlock( &(cnEnv_ahmed->mailboxHandles.handleslock) );
        release_kspinlock( &(cnBox_ahmed->lk) );
        return E_MB_HANDLES_FULL;
    }
    cnList_ahmed[cnSpot_ahmed] = cnEnv_ahmed->env_id;
    cnHndl_ahmed->mailboxVA = (uint32)cnBox_ahmed;
    cnHndl_ahmed->connectionType = connectType;
    LIST_INSERT_TAIL( &(cnEnv_ahmed->mailboxHandles.mailbox_handles_list), cnHndl_ahmed );
    release_kspinlock( &(cnEnv_ahmed->mailboxHandles.handleslock) );
    release_kspinlock( &(cnBox_ahmed->lk) );

    return (int)((uint32)cnHndl_ahmed & 0x7FFFFFFF);
}

int sys_ipc_disconnect(uint32 mailboxHandle)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [4] sys_ipc_disconnect
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_disconnect() is not implemented yet...!!");

    struct Env* dcEnv_ahmed = get_cpu_proc();

    if( dcEnv_ahmed == NULL )
        return E_MB_NOT_EXIST;
    acquire_kspinlock( &(dcEnv_ahmed->mailboxHandles.handleslock) );
    struct MailboxHandle* dcHndl_ahmed = hndlByVal_ahmed( dcEnv_ahmed, mailboxHandle );
    if( dcHndl_ahmed == NULL )
    {
        release_kspinlock( &(dcEnv_ahmed->mailboxHandles.handleslock) );
        return E_MB_NOT_EXIST;
    }
    uint8 dcRole_ahmed = dcHndl_ahmed->connectionType;
    release_kspinlock( &(dcEnv_ahmed->mailboxHandles.handleslock) );

    if( dcRole_ahmed == MB_OWNER )
        return E_MB_INV_REQUEST;
    struct Mailbox* dcBox_ahmed = NULL;
    int dcRes_ahmed = ipc_get_mailbox( mailboxHandle, &dcBox_ahmed, dcRole_ahmed );
    if( dcRes_ahmed < 0 )
        return dcRes_ahmed;
    int dcIdx_ahmed = pubIdx_ahmed( dcBox_ahmed );
    if( dcIdx_ahmed < 0 )
        return E_MB_NOT_EXIST;

    acquire_kspinlock( &(dcBox_ahmed->lk) );
    dcRes_ahmed = pubMayUse_ahmed( dcBox_ahmed, dcIdx_ahmed, dcEnv_ahmed, dcRole_ahmed );
    if( dcRes_ahmed == 0 )
    {
        uint32* dcList_ahmed = (dcRole_ahmed == MB_SENDER) ? dcBox_ahmed->senders : dcBox_ahmed->receivers;
        int dcCap_ahmed = (dcRole_ahmed == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
        for( int dcIt_ahmed = 0; dcIt_ahmed < dcCap_ahmed; dcIt_ahmed++ )
        {
            if( dcList_ahmed[dcIt_ahmed] == dcEnv_ahmed->env_id ) dcList_ahmed[dcIt_ahmed] = 0;
        }
        acquire_kspinlock( &(dcEnv_ahmed->mailboxHandles.handleslock) );
        struct MailboxHandle* dcDropHndl_ahmed = hndlByBox_ahmed( dcEnv_ahmed, dcBox_ahmed, dcRole_ahmed );
        if( dcDropHndl_ahmed != NULL )
        {
            LIST_REMOVE( &(dcEnv_ahmed->mailboxHandles.mailbox_handles_list), dcDropHndl_ahmed );
            free_mailbox_handle( dcEnv_ahmed, dcDropHndl_ahmed );
        }
        release_kspinlock( &(dcEnv_ahmed->mailboxHandles.handleslock) );
    }
    release_kspinlock( &(dcBox_ahmed->lk) );
    return dcRes_ahmed;
}

int sys_ipc_broadcast(uint32 destMailboxHandle, struct Message *msg)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [7] sys_ipc_broadcast
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_broadcast() is not implemented yet...!!");

    struct Env* bcEnv_ahmed = get_cpu_proc();

    if( bcEnv_ahmed == NULL || !msgPtrOk_hany( msg ) )
        return E_MB_INV_MSG;
    uint32 bcFrom_ahmed = msg->senderID;
    uint32 bcTo_ahmed = msg->receiverID;
    uint8 bcKind_ahmed = msg->type;
    uint16 bcLen_ahmed = 0;
    uint8 bcBody_ahmed[MSG_MAX_SIZE];
    if( bcKind_ahmed < MSG_DATA || bcKind_ahmed > MSG_SHR_MEM )
        return E_MB_INV_MSG;
    if( bcKind_ahmed == MSG_DATA )
    {
        bcLen_ahmed = msg->length;
        if( bcLen_ahmed > MSG_MAX_SIZE )
            return E_MB_INV_MSG;
        memcpy( bcBody_ahmed, msg->data, bcLen_ahmed );
    }
    if( bcFrom_ahmed != bcEnv_ahmed->env_id || bcTo_ahmed != UINT_MAX )
        return E_MB_INV_MSG;

    struct Mailbox* bcBox_ahmed = NULL;
    int bcRes_ahmed = ipc_get_mailbox( destMailboxHandle, &bcBox_ahmed, MB_SENDER );
    if( bcRes_ahmed < 0 )
        return bcRes_ahmed;
    int bcIdx_ahmed = pubIdx_ahmed( bcBox_ahmed );
    if( bcIdx_ahmed < 0 )
        return E_MB_NOT_EXIST;
    uint32 bcIds_ahmed[MB_MAX_RECEIVERS];
    int bcCnt_ahmed = 0;
    acquire_kspinlock( &(bcBox_ahmed->lk) );
    bcRes_ahmed = pubMayUse_ahmed( bcBox_ahmed, bcIdx_ahmed, bcEnv_ahmed, MB_SENDER );
    if( bcRes_ahmed == 0 )
    {
        for( int bcGatherIt_ahmed = 0; bcGatherIt_ahmed < MB_MAX_RECEIVERS; bcGatherIt_ahmed++ )
        {
            if( bcBox_ahmed->receivers[bcGatherIt_ahmed] != 0 )
                bcIds_ahmed[bcCnt_ahmed++] = bcBox_ahmed->receivers[bcGatherIt_ahmed];
        }
    }
    release_kspinlock( &(bcBox_ahmed->lk) );
    if( bcRes_ahmed < 0 )
        return bcRes_ahmed;

    int bcMissed_ahmed = 0;
    for( int bcSendIt_ahmed = 0; bcSendIt_ahmed < bcCnt_ahmed; bcSendIt_ahmed++ )
    {
        struct Env* bcPeer_ahmed = NULL;
        if( envid2env( bcIds_ahmed[bcSendIt_ahmed], &bcPeer_ahmed, 0 ) < 0 || bcPeer_ahmed == NULL )
            continue;
        acquire_kspinlock( &(bcPeer_ahmed->mailboxHandles.handleslock) );
        int bcStillOn_ahmed = (hndlByBox_ahmed( bcPeer_ahmed, bcBox_ahmed, MB_RECEIVER ) != NULL);
        release_kspinlock( &(bcPeer_ahmed->mailboxHandles.handleslock) );
        if( !bcStillOn_ahmed )
            continue;
        int bcPeerSlot_ahmed = prvSlot_hany( bcPeer_ahmed );
        struct Mailbox* bcPeerBox_ahmed = bcPeer_ahmed->myMailBox;
        if( bcPeerSlot_ahmed < 0 || bcPeerBox_ahmed == NULL )
        {
            bcMissed_ahmed++;
            continue;
        }

        struct Message* bcCopy_ahmed = kmalloc( sizeof( struct Message ) );
        if( bcCopy_ahmed == NULL )
        {
            bcMissed_ahmed++;
            continue;
        }
        memset( bcCopy_ahmed, 0, sizeof( struct Message ) );
        bcCopy_ahmed->senderID = bcFrom_ahmed;
        bcCopy_ahmed->receiverID = bcTo_ahmed;
        bcCopy_ahmed->type = bcKind_ahmed;
        if( bcKind_ahmed == MSG_DATA )
        {
            memcpy( bcCopy_ahmed->data, bcBody_ahmed, bcLen_ahmed );
            bcCopy_ahmed->length = bcLen_ahmed;
        }
        acquire_kspinlock( &(bcPeerBox_ahmed->lk) );
        if( gs_prvAlive_hany[bcPeerSlot_ahmed] && bcPeer_ahmed->myMailBox == bcPeerBox_ahmed && bcPeerBox_ahmed->msgsCnt < bcPeerBox_ahmed->msgsMaxCnt )
        {
            LIST_INSERT_TAIL( &(bcPeerBox_ahmed->messages), bcCopy_ahmed );
            bcPeerBox_ahmed->msgsCnt++;
            wakeup_one( &(bcPeerBox_ahmed->blockedReceivers) );
            bcCopy_ahmed = NULL;
        }
        release_kspinlock( &(bcPeerBox_ahmed->lk) );
        if( bcCopy_ahmed != NULL )
        {
            kfree( bcCopy_ahmed );
            bcMissed_ahmed++;
        }
    }

    return bcMissed_ahmed;
}
