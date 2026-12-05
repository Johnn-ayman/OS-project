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

static struct Mailbox private_mb_pool[NENV];
static uint8 private_mb_live[NENV];
static uint32 private_mb_gen[NENV];

static inline int
private_mb_slot(struct Env* e) {
	int slot = e - envs;

	if (slot < 0 || slot >= NENV) return -1;

	return slot;
}

static inline int
user_msg_ok(struct Message* msg) {
	uint32 va = (uint32)msg;

	return (msg != NULL && va < USER_TOP && (USER_TOP - va) >= sizeof(struct Message));
}

static void
post_send_inv_mb(struct Env* deleted, struct Env* s) {
	if (s == deleted) return;
	int slot = private_mb_slot(s);
	struct Mailbox* smb = s->myMailBox;
	if (slot < 0 || smb == NULL) return;

	struct Message* m = kmalloc(sizeof(struct Message));
	if (m == NULL) return;
	memset(m, 0, sizeof(struct Message));
	m->senderID = deleted->env_id;
	m->receiverID = s->env_id;
	m->type = MSG_SEND_INV_MB;
	m->length = 0;

	acquire_kspinlock(&(smb->lk));
	if (private_mb_live[slot] && s->myMailBox == smb && smb->msgsCnt < smb->msgsMaxCnt) {
		LIST_INSERT_TAIL(&(smb->messages), m);
		smb->msgsCnt++;
		wakeup_one(&(smb->blockedReceivers));
		m = NULL;
	}
	release_kspinlock(&(smb->lk));

	if (m != NULL) kfree(m);
}

static struct Mailbox public_mb_pool[MB_MAX_LIST_SIZE];
static uint8 public_mb_live[MB_MAX_LIST_SIZE];
static uint32 public_mb_gen[MB_MAX_LIST_SIZE];
static struct kspinlock mailbox_list_lock;

static inline int
public_mb_index( struct Mailbox* mb )
{
    if( mb < &(public_mb_pool[0]) || mb >= &(public_mb_pool[MB_MAX_LIST_SIZE]) )
        return -1;
    return mb - public_mb_pool;
}

static inline int
qlock_enter( void )
{
    int held = holding_kspinlock( &ProcessQueues.qlock );

    if( !held ) acquire_kspinlock( &ProcessQueues.qlock );
    return held;
}
static inline void
qlock_leave( int held )
{
    if( !held ) release_kspinlock( &ProcessQueues.qlock );
}

static struct MailboxHandle*
find_handle_by_value( struct Env* e, uint32 handleVal )
{
    uint32 addr = handleVal | 0x80000000;
    struct MailboxHandle* h = NULL;

    LIST_FOREACH( h, &(e->mailboxHandles.mailbox_handles_list), MailboxHandle )
    {
        if( (uint32)h == addr )
            return h;
    }
    return NULL;
}

static struct MailboxHandle*
find_handle_by_mailbox( struct Env* e, struct Mailbox* mb, int type )
{
    struct MailboxHandle* h = NULL;

    LIST_FOREACH( h, &(e->mailboxHandles.mailbox_handles_list), MailboxHandle )
    {
        if( h->mailboxVA == (uint32)mb && (type == 0 || h->connectionType == type) )
            return h;
    }
    return NULL;
}

static int
public_mb_access_check( struct Mailbox* mb, int idx, struct Env* cur, uint8 connectType )
{
    if( !public_mb_live[idx] )
        return E_MB_NOT_EXIST;
    if( mb->ownerID == cur->env_id )
        return 0;
    uint32* arr = (connectType == MB_SENDER) ? mb->senders : mb->receivers;
    int cnt = (connectType == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
    for( int i = 0; i < cnt; i++ )
    {
        if( arr[i] == cur->env_id )
            return 0;
    }
    return E_MB_INV_REQUEST;
}

static int
copy_user_name( const char* name, char* kname )
{
    uint32 start = (uint32)name;

    if( name == NULL || CHECK_IF_KERNEL_ADDRESS( start ) )
        return -1;
    uint32 avail = USER_TOP - start;
    uint32 bound = (avail < NAMELEN) ? avail : NAMELEN;
    uint32 len = strnlen( name, bound );
    if( len == bound )
        return -1;
    strncpy( kname, name, len );
    kname[len] = '\0';
    return 0;
}

static void
post_public_inv_mb( uint32 senderID, struct Env* s, uint8 type )
{
    int slot = private_mb_slot( s );
    struct Mailbox* smb = s->myMailBox;

    if( slot < 0 || smb == NULL ) return;

    struct Message* m = kmalloc( sizeof( struct Message ) );
    if( m == NULL ) return;
    memset( m, 0, sizeof( struct Message ) );
    m->senderID = senderID;
    m->receiverID = s->env_id;
    m->type = type;
    m->length = 0;

    acquire_kspinlock( &(smb->lk) );
    if( private_mb_live[slot] && s->myMailBox == smb && smb->msgsCnt < smb->msgsMaxCnt )
    {
        LIST_INSERT_TAIL( &(smb->messages), m );
        smb->msgsCnt++;
        int held = qlock_enter();
        wakeup_one( &(smb->blockedReceivers) );
        qlock_leave( held );
        m = NULL;
    }
    release_kspinlock( &(smb->lk) );

    if( m != NULL ) kfree( m );
}

static int
ipc_destroy_public_mailbox( struct Mailbox* mb )
{
    int idx = public_mb_index( mb );

    if( idx < 0 )
        return E_MB_NOT_EXIST;

    acquire_kspinlock( &mailbox_list_lock );
    acquire_kspinlock( &(mb->lk) );
    if( !public_mb_live[idx] )
    {
        release_kspinlock( &(mb->lk) );
        release_kspinlock( &mailbox_list_lock );
        return E_MB_NOT_EXIST;
    }
    public_mb_live[idx] = 0;
    public_mb_gen[idx]++;
    LIST_REMOVE( &mailbox_list, mb );
    release_kspinlock( &mailbox_list_lock );
    uint32 ownerID = mb->ownerID;
    uint32 ids[1 + MB_MAX_SENDERS + MB_MAX_RECEIVERS];
    uint8 types[1 + MB_MAX_SENDERS + MB_MAX_RECEIVERS];
    int n = 0;
    if( ownerID != 0 )
    {
        ids[n] = ownerID; types[n] = MB_OWNER; n++;
    }
    for( int i = 0; i < MB_MAX_SENDERS; i++ )
    {
        if( mb->senders[i] != 0 )
        {
        ids[n] = mb->senders[i]; types[n] = MB_SENDER; n++; }
    }
    for( int i = 0; i < MB_MAX_RECEIVERS; i++ )
    {
        if( mb->receivers[i] != 0 )
        {
        ids[n] = mb->receivers[i]; types[n] = MB_RECEIVER; n++; }
    }

    struct Message* m;
    while( (m = LIST_FIRST( &(mb->messages) )) != NULL )
    {
        LIST_REMOVE( &(mb->messages), m );
        kfree( m );
    }
    struct Env_Queue dsenders, dreceivers;
    init_queue( &dsenders );
    init_queue( &dreceivers );
    {
        int held = qlock_enter();
        struct Env* b;
        while( (b = dequeue( &(mb->blockedSenders.queue) )) != NULL )
            enqueue( &dsenders, b );
        while( (b = dequeue( &(mb->blockedReceivers.queue) )) != NULL )
            enqueue( &dreceivers, b );
        qlock_leave( held );
    }
    memset( mb->senders, 0, sizeof( mb->senders ) );
    memset( mb->receivers, 0, sizeof( mb->receivers ) );
    memset( mb->name, 0, NAMELEN );
    mb->ownerID = 0;
    mb->msgsCnt = 0;
    mb->msgsMaxCnt = 0;

    for( int k = 0; k < n; k++ )
    {
        struct Env* r = NULL;
        if( envid2env( ids[k], &r, 0 ) < 0 || r == NULL )
            continue;
        acquire_kspinlock( &(r->mailboxHandles.handleslock) );
        struct MailboxHandle* h = find_handle_by_mailbox( r, mb, types[k] );
        if( h != NULL )
        {
            LIST_REMOVE( &(r->mailboxHandles.mailbox_handles_list), h );
            free_mailbox_handle( r, h );
        }
        release_kspinlock( &(r->mailboxHandles.handleslock) );
    }
    release_kspinlock( &(mb->lk) );

    struct Env* s;
    while( (s = dequeue( &dsenders )) != NULL )
    {
        post_public_inv_mb( ownerID, s, MSG_SEND_INV_MB );
        int held = qlock_enter();
        sched_insert_ready( s );
        qlock_leave( held );
    }
    while( (s = dequeue( &dreceivers )) != NULL )
    {
        post_public_inv_mb( ownerID, s, MSG_RCV_INV_MB );
        int held = qlock_enter();
        sched_insert_ready( s );
        qlock_leave( held );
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

	int slot = (e == NULL) ? -1 : private_mb_slot(e);

	if (slot < 0 || mailboxSize == 0 || mailboxSize > MB_MAX_MESSAGES)
		return E_MB_INV_REQUEST;
	struct Mailbox* mb = &(private_mb_pool[slot]);
	acquire_kspinlock(&(mb->lk));
	{
		if (mb->lk.name[0] == 0)
			strcpy(mb->lk.name, "private mailbox lk");

		if (private_mb_live[slot]) {
			if (e->myMailBox == mb) {
				release_kspinlock(&(mb->lk));
				return 0;
			}
			if (e->myMailBox != NULL) {
				release_kspinlock(&(mb->lk));
				return E_MB_INV_REQUEST;
			}
			private_mb_live[slot] = 0;
			private_mb_gen[slot]++;
			struct Message* m;
			while ((m = LIST_FIRST(&(mb->messages))) != NULL) {
				LIST_REMOVE(&(mb->messages), m);
				kfree(m);
			}
			wakeup_all(&(mb->blockedSenders));
		}
		LIST_INIT(&(mb->messages));
		mb->msgsCnt = 0;
		mb->msgsMaxCnt = mailboxSize;
		mb->ownerID = 0;
		memset(mb->name, 0, NAMELEN);
		memset(mb->senders, 0, sizeof(mb->senders));
		memset(mb->receivers, 0, sizeof(mb->receivers));
		int qlock_held = holding_kspinlock(&ProcessQueues.qlock);
		if (!qlock_held) acquire_kspinlock(&ProcessQueues.qlock);
		init_channel(&(mb->blockedSenders), "private mb senders");
		init_channel(&(mb->blockedReceivers), "private mb receivers");
		if (!qlock_held) release_kspinlock(&ProcessQueues.qlock);

		private_mb_live[slot] = 1;
		e->myMailBox = mb;
	}
	release_kspinlock(&(mb->lk));
	return 0;
}
int ipc_delete_env_mailbox(struct Env *e)
{
	//TODO: [PROJECT'26.IM#4] IPC#1 - [3] ipc_delete_env_mailbox
	//Your code is here
	//Comment the following line
	//panic("ipc_delete_env_mailbox() is not implemented yet...!!");

	int slot = (e == NULL) ? -1 : private_mb_slot(e);

	if (slot < 0)
		return E_MB_INV_REQUEST;
	struct Mailbox* mb = e->myMailBox;
	if (mb == NULL)
		return E_MB_NOT_EXIST;
	acquire_kspinlock(&(mb->lk));
	if (!private_mb_live[slot] || e->myMailBox != mb) {
		release_kspinlock(&(mb->lk));
		return E_MB_NOT_EXIST;
	}
	private_mb_live[slot] = 0;
	private_mb_gen[slot]++;
	struct Message* m;
	while ((m = LIST_FIRST(&(mb->messages))) != NULL) {
		LIST_REMOVE(&(mb->messages), m);
		kfree(m);
	}
	mb->msgsCnt = 0;

	struct Env_Queue detached;
	init_queue(&detached);
	{
		int qlock_held = holding_kspinlock(&ProcessQueues.qlock);
		if (!qlock_held) acquire_kspinlock(&ProcessQueues.qlock);
		struct Env* s;
		while ((s = dequeue(&(mb->blockedSenders.queue))) != NULL)
			enqueue(&detached, s);
		if (!qlock_held) release_kspinlock(&ProcessQueues.qlock);
	}
	mb->ownerID = 0;
	memset(mb->name, 0, NAMELEN);
	mb->msgsMaxCnt = 0;
	memset(mb->senders, 0, sizeof(mb->senders));
	memset(mb->receivers, 0, sizeof(mb->receivers));
	e->myMailBox = NULL;
	release_kspinlock(&(mb->lk));
	{
		struct Env* s;
		while ((s = dequeue(&detached)) != NULL) {
			post_send_inv_mb(e, s);

			int qlock_held = holding_kspinlock(&ProcessQueues.qlock);
			if (!qlock_held) acquire_kspinlock(&ProcessQueues.qlock);
			sched_insert_ready(s);
			if (!qlock_held) release_kspinlock(&ProcessQueues.qlock);
		}
	}

	return 0;
}

int ipc_delete_env_public_mailboxes( struct Env* e )
{
    if( e == NULL )
        return E_MB_INV_REQUEST;

    struct Mailbox* owned[MB_MAX_HANDLES];
    int n = 0;
    acquire_kspinlock( &(e->mailboxHandles.handleslock) );
    {
        struct MailboxHandle* h = NULL;
        LIST_FOREACH( h, &(e->mailboxHandles.mailbox_handles_list), MailboxHandle )
        {
            if( h->connectionType == MB_OWNER && n < MB_MAX_HANDLES )
                owned[n++] = (struct Mailbox*)(h->mailboxVA);
        }
    }
    release_kspinlock( &(e->mailboxHandles.handleslock) );

    for( int i = 0; i < n; i++ )
    {
        ipc_destroy_public_mailbox( owned[i] );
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

    struct Env* cur = get_cpu_proc();

    if( cur == NULL || mb == NULL )
        return E_MB_NOT_EXIST;
    acquire_kspinlock( &(cur->mailboxHandles.handleslock) );
    struct MailboxHandle* h = find_handle_by_value( cur, mailboxHandle );
    if( h == NULL )
    {
        release_kspinlock( &(cur->mailboxHandles.handleslock) );
        return E_MB_NOT_EXIST;
    }
    uint32 mbVA = h->mailboxVA;
    uint8 hType = h->connectionType;
    release_kspinlock( &(cur->mailboxHandles.handleslock) );

    struct Mailbox* m = (struct Mailbox*)mbVA;
    int idx = public_mb_index( m );
    if( idx < 0 )
        return E_MB_NOT_EXIST;
    int ret = 0;
    acquire_kspinlock( &(m->lk) );
    if( !public_mb_live[idx] )
    {
        ret = E_MB_NOT_EXIST;
    }
    else if( connectType == MB_OWNER )
    {
        if( hType != MB_OWNER || m->ownerID != cur->env_id )
            ret = E_MB_INV_OWNER;
    }
    else if( connectType == MB_SENDER || connectType == MB_RECEIVER )
    {
        if( hType == MB_OWNER )
        {
            if( m->ownerID != cur->env_id )
                ret = E_MB_INV_OWNER;
        }
        else if( hType != connectType )
        {
            ret = E_MB_INV_REQUEST;
        }
        else
        {
            ret = public_mb_access_check( m, idx, cur, connectType );
        }
    }
    else
    {
        ret = E_MB_INV_REQUEST;
    }
    release_kspinlock( &(m->lk) );

    if( ret == 0 )
        *mb = m;
    return ret;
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

	struct Env* cur = get_cpu_proc();

	if (cur == NULL || !user_msg_ok(msg))
		return E_MB_INV_MSG;

	uint32 senderID = msg->senderID;
	uint32 receiverID = msg->receiverID;
	uint8 type = msg->type;
	uint16 length = 0;
	if (type < MSG_DATA || type > MSG_SHR_MEM)
		return E_MB_INV_MSG;
	if (type == MSG_DATA) {
		length = msg->length;
		if (length > MSG_MAX_SIZE)
			return E_MB_INV_MSG;
	}
	if (senderID != cur->env_id)
		return E_MB_INV_MSG;

	struct Mailbox* mb = NULL;
	struct Env* dest = NULL;
	int slot = -1;
	if (destMailboxHandle == 0) {
		if (receiverID == 0 || envid2env(receiverID, &dest, 0) < 0 || dest == NULL)
			return E_MB_NOT_EXIST;
		slot = private_mb_slot(dest);
		mb = dest->myMailBox;
		if (slot < 0 || mb == NULL)
			return E_MB_NOT_EXIST;
	}
	else {
		int ret = ipc_get_mailbox(destMailboxHandle, &mb, MB_SENDER);
		if (ret < 0)
			return ret;
		if (mb == NULL)
			return E_MB_NOT_EXIST;
	}
	struct Message* nm = kmalloc(sizeof(struct Message));
	if (nm == NULL)
		return E_NO_MEM;
	memset(nm, 0, sizeof(struct Message));
	nm->senderID = senderID;
	nm->receiverID = receiverID;
	nm->type = type;
	if (type == MSG_DATA) {
		memcpy(nm->data, msg->data, length);
		nm->length = length;
	}
	else {
		nm->length = 0;
	}

	acquire_kspinlock(&(mb->lk));
	uint32 gen0 = 0;
	int pidx = -1;
	if (slot >= 0) {
		if (!private_mb_live[slot] || dest->myMailBox != mb) {
			release_kspinlock(&(mb->lk));
			kfree(nm);
			return E_MB_NOT_EXIST;
		}
		gen0 = private_mb_gen[slot];
	}
	else {
		pidx = public_mb_index(mb);
		int pret = (pidx < 0) ? E_MB_NOT_EXIST : public_mb_access_check(mb, pidx, cur, MB_SENDER);
		if (pret < 0) {
			release_kspinlock(&(mb->lk));
			kfree(nm);
			return pret;
		}
		gen0 = public_mb_gen[pidx];
	}

	while (mb->msgsCnt >= mb->msgsMaxCnt) {
		sleep(&(mb->blockedSenders), &(mb->lk));
		if (slot >= 0 && (!private_mb_live[slot] || private_mb_gen[slot] != gen0)) {
			release_kspinlock(&(mb->lk));
			kfree(nm);
			return E_MB_NOT_EXIST;
		}
		if (slot < 0 && (!public_mb_live[pidx] || public_mb_gen[pidx] != gen0)) {
			release_kspinlock(&(mb->lk));
			kfree(nm);
			return E_MB_NOT_EXIST;
		}
	}

	LIST_INSERT_TAIL(&(mb->messages), nm);
	mb->msgsCnt++;
	wakeup_one(&(mb->blockedReceivers));
	release_kspinlock(&(mb->lk));

	return 0;
}
int sys_ipc_receive(uint32 srcMailboxHandle, struct Message *msg)
{
	//TODO: [PROJECT'26.IM#4] IPC#1 - [7] sys_ipc_receive
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_receive() is not implemented yet...!!");

	struct Env* cur = get_cpu_proc();

	if (cur == NULL || !user_msg_ok(msg))
		return E_MB_INV_MSG;

	uint32 receiverID = msg->receiverID;
	uint32 reqLen = msg->length;
	if (reqLen > MSG_MAX_SIZE)
		return E_MB_INV_MSG;
	if (receiverID != cur->env_id && receiverID != UINT_MAX)
		return E_MB_INV_MSG;
	struct Mailbox* mb = NULL;
	int slot = -1;
	if (srcMailboxHandle == 0) {
		slot = private_mb_slot(cur);
		mb = cur->myMailBox;
		if (slot < 0 || mb == NULL)
			return E_MB_NOT_EXIST;
	}
	else {
		int ret = ipc_get_mailbox(srcMailboxHandle, &mb, MB_RECEIVER);
		if (ret < 0)
			return ret;
		if (mb == NULL)
			return E_MB_NOT_EXIST;
	}

	acquire_kspinlock(&(mb->lk));
	uint32 gen0 = 0;
	int pidx = -1;
	if (slot >= 0) {
		if (!private_mb_live[slot] || cur->myMailBox != mb) {
			release_kspinlock(&(mb->lk));
			return E_MB_NOT_EXIST;
		}
		gen0 = private_mb_gen[slot];
	}
	else {
		pidx = public_mb_index(mb);
		int pret = (pidx < 0) ? E_MB_NOT_EXIST : public_mb_access_check(mb, pidx, cur, MB_RECEIVER);
		if (pret < 0) {
			release_kspinlock(&(mb->lk));
			return pret;
		}
		gen0 = public_mb_gen[pidx];
	}
	while (mb->msgsCnt == 0 || LIST_FIRST(&(mb->messages)) == NULL) {
		sleep(&(mb->blockedReceivers), &(mb->lk));
		if (slot >= 0 && (!private_mb_live[slot] || private_mb_gen[slot] != gen0)) {
			release_kspinlock(&(mb->lk));
			return E_MB_NOT_EXIST;
		}
		if (slot < 0 && (!public_mb_live[pidx] || public_mb_gen[pidx] != gen0)) {
			release_kspinlock(&(mb->lk));
			return E_MB_NOT_EXIST;
		}
	}

	struct Message* m = LIST_FIRST(&(mb->messages));
	LIST_REMOVE(&(mb->messages), m);
	mb->msgsCnt--;

	wakeup_one(&(mb->blockedSenders));
	if (mb->msgsCnt == 0)
		wakeup_all(&(mb->blockedSenders));
	release_kspinlock(&(mb->lk));
	msg->senderID = m->senderID;
	msg->receiverID = m->receiverID;
	msg->type = m->type;
	if (m->type == MSG_DATA) {
		uint32 n = (m->length < reqLen) ? m->length : reqLen;
		if (n > 0)
			memcpy(msg->data, m->data, n);
		if (reqLen > n)
			memset(msg->data + n, 0, reqLen - n);
		msg->length = m->length;
	}
	else {
		msg->length = 0;
	}

	kfree(m);

	return 0;
}
int sys_ipc_create_mailbox(char *mailboxName)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [1] sys_ipc_create_mailbox
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_create_mailbox() is not implemented yet...!!");

    struct Env* cur = get_cpu_proc();

    if( cur == NULL )
        return E_MB_INV_REQUEST;
    char kname[NAMELEN];
    if( copy_user_name( mailboxName, kname ) < 0 )
        return E_MB_INV_REQUEST;
    uint32 owner = cur->env_id;
    acquire_kspinlock( &mailbox_list_lock );
    if( mailbox_list_lock.name[0] == 0 )
        strcpy( mailbox_list_lock.name, "public mailbox list lk" );

    struct Mailbox* it = NULL;
    LIST_FOREACH( it, &mailbox_list, Mailbox )
    {
        if( it->ownerID == owner && strcmp( it->name, kname ) == 0 )
        {
            release_kspinlock( &mailbox_list_lock );
            return E_MB_EXIST;
        }
    }
    if( LIST_SIZE( &mailbox_list ) >= MB_MAX_LIST_SIZE )
    {
        release_kspinlock( &mailbox_list_lock );
        return E_MB_LIST_FULL;
    }
    acquire_kspinlock( &(cur->mailboxHandles.handleslock) );
    int handlesFull = (LIST_SIZE( &(cur->mailboxHandles.mailbox_handles_list) ) >= MB_MAX_HANDLES);
    release_kspinlock( &(cur->mailboxHandles.handleslock) );
    if( handlesFull )
    {
        release_kspinlock( &mailbox_list_lock );
        return E_MB_HANDLES_FULL;
    }

    int idx = -1;
    for( int i = 0; i < MB_MAX_LIST_SIZE; i++ )
    {
        if( !public_mb_live[i] )
        {
        idx = i; break; }
    }
    if( idx < 0 )
    {
        release_kspinlock( &mailbox_list_lock );
        return E_NO_MEM;
    }
    struct Mailbox* mb = &(public_mb_pool[idx]);
    acquire_kspinlock( &(mb->lk) );
    if( mb->lk.name[0] == 0 )
        strcpy( mb->lk.name, "public mailbox lk" );
    LIST_INIT( &(mb->messages) );
    mb->msgsCnt = 0;
    mb->msgsMaxCnt = MB_MAX_MESSAGES;
    mb->ownerID = owner;
    memset( mb->name, 0, NAMELEN );
    strcpy( mb->name, kname );
    memset( mb->senders, 0, sizeof( mb->senders ) );
    memset( mb->receivers, 0, sizeof( mb->receivers ) );
    {
        int held = qlock_enter();
        init_channel( &(mb->blockedSenders), "public mb senders" );
        init_channel( &(mb->blockedReceivers), "public mb receivers" );
        qlock_leave( held );
    }
    acquire_kspinlock( &(cur->mailboxHandles.handleslock) );
    struct MailboxHandle* h = NULL;
    if( LIST_SIZE( &(cur->mailboxHandles.mailbox_handles_list) ) < MB_MAX_HANDLES )
        h = allocate_mailbox_handle( cur );
    if( h == NULL )
    {
        release_kspinlock( &(cur->mailboxHandles.handleslock) );
        release_kspinlock( &(mb->lk) );
        release_kspinlock( &mailbox_list_lock );
        return E_MB_HANDLES_FULL;
    }

    h->mailboxVA = (uint32)mb;
    h->connectionType = MB_OWNER;
    LIST_INSERT_TAIL( &(cur->mailboxHandles.mailbox_handles_list), h );
    public_mb_live[idx] = 1;
    LIST_INSERT_TAIL( &mailbox_list, mb );
    release_kspinlock( &(cur->mailboxHandles.handleslock) );
    release_kspinlock( &(mb->lk) );
    release_kspinlock( &mailbox_list_lock );

    return (int)((uint32)h & 0x7FFFFFFF);
}

int sys_ipc_delete_mailbox(uint32 mailboxHandle)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [2] sys_ipc_delete_mailbox
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_delete_mailbox() is not implemented yet...!!");

    struct Mailbox* mb = NULL;
    int ret = ipc_get_mailbox( mailboxHandle, &mb, MB_OWNER );

    if( ret < 0 )
        return ret;

    return ipc_destroy_public_mailbox( mb );
}

int sys_ipc_connect(uint32 ownerID, char *mailboxName, uint8 connectType)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [3] sys_ipc_connect
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_connect() is not implemented yet...!!");

    struct Env* cur = get_cpu_proc();

    if( cur == NULL )
        return E_MB_INV_REQUEST;
    if( connectType != MB_SENDER && connectType != MB_RECEIVER )
        return E_MB_INV_REQUEST;
    char kname[NAMELEN];
    if( copy_user_name( mailboxName, kname ) < 0 )
        return E_MB_INV_REQUEST;
    acquire_kspinlock( &mailbox_list_lock );
    if( mailbox_list_lock.name[0] == 0 )
        strcpy( mailbox_list_lock.name, "public mailbox list lk" );
    struct Mailbox* mb = NULL;
    struct Mailbox* it = NULL;
    LIST_FOREACH( it, &mailbox_list, Mailbox )
    {
        if( it->ownerID == ownerID && strcmp( it->name, kname ) == 0 )
        {
            mb = it;
            break;
        }
    }
    if( mb == NULL )
    {
        release_kspinlock( &mailbox_list_lock );
        return E_MB_NOT_EXIST;
    }
    if( mb->ownerID == cur->env_id )
    {
        release_kspinlock( &mailbox_list_lock );
        return E_MB_INV_REQUEST;
    }

    acquire_kspinlock( &(mb->lk) );
    release_kspinlock( &mailbox_list_lock );
    acquire_kspinlock( &(cur->mailboxHandles.handleslock) );
    if( find_handle_by_mailbox( cur, mb, 0 ) != NULL )
    {
        release_kspinlock( &(cur->mailboxHandles.handleslock) );
        release_kspinlock( &(mb->lk) );
        return E_MB_ENV_CONNECTED;
    }

    for( int i = 0; i < MB_MAX_SENDERS; i++ )
    {
        if( mb->senders[i] == cur->env_id ) mb->senders[i] = 0;
    }
    for( int i = 0; i < MB_MAX_RECEIVERS; i++ )
    {
        if( mb->receivers[i] == cur->env_id ) mb->receivers[i] = 0;
    }
    if( LIST_SIZE( &(cur->mailboxHandles.mailbox_handles_list) ) >= MB_MAX_HANDLES )
    {
        release_kspinlock( &(cur->mailboxHandles.handleslock) );
        release_kspinlock( &(mb->lk) );
        return E_MB_HANDLES_FULL;
    }
    uint32* arr = (connectType == MB_SENDER) ? mb->senders : mb->receivers;
    int cnt = (connectType == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
    int slot = -1;
    for( int i = 0; i < cnt; i++ )
    {
        if( arr[i] == 0 )
        {
        slot = i; break; }
    }
    if( slot < 0 )
    {
        release_kspinlock( &(cur->mailboxHandles.handleslock) );
        release_kspinlock( &(mb->lk) );
        return E_MB_INV_REQUEST;
    }

    struct MailboxHandle* h = allocate_mailbox_handle( cur );
    if( h == NULL )
    {
        release_kspinlock( &(cur->mailboxHandles.handleslock) );
        release_kspinlock( &(mb->lk) );
        return E_MB_HANDLES_FULL;
    }
    arr[slot] = cur->env_id;
    h->mailboxVA = (uint32)mb;
    h->connectionType = connectType;
    LIST_INSERT_TAIL( &(cur->mailboxHandles.mailbox_handles_list), h );
    release_kspinlock( &(cur->mailboxHandles.handleslock) );
    release_kspinlock( &(mb->lk) );

    return (int)((uint32)h & 0x7FFFFFFF);
}

int sys_ipc_disconnect(uint32 mailboxHandle)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [4] sys_ipc_disconnect
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_disconnect() is not implemented yet...!!");

    struct Env* cur = get_cpu_proc();

    if( cur == NULL )
        return E_MB_NOT_EXIST;
    acquire_kspinlock( &(cur->mailboxHandles.handleslock) );
    struct MailboxHandle* h = find_handle_by_value( cur, mailboxHandle );
    if( h == NULL )
    {
        release_kspinlock( &(cur->mailboxHandles.handleslock) );
        return E_MB_NOT_EXIST;
    }
    uint8 hType = h->connectionType;
    release_kspinlock( &(cur->mailboxHandles.handleslock) );

    if( hType == MB_OWNER )
        return E_MB_INV_REQUEST;
    struct Mailbox* mb = NULL;
    int ret = ipc_get_mailbox( mailboxHandle, &mb, hType );
    if( ret < 0 )
        return ret;
    int idx = public_mb_index( mb );
    if( idx < 0 )
        return E_MB_NOT_EXIST;

    acquire_kspinlock( &(mb->lk) );
    ret = public_mb_access_check( mb, idx, cur, hType );
    if( ret == 0 )
    {
        uint32* arr = (hType == MB_SENDER) ? mb->senders : mb->receivers;
        int cnt = (hType == MB_SENDER) ? MB_MAX_SENDERS : MB_MAX_RECEIVERS;
        for( int i = 0; i < cnt; i++ )
        {
            if( arr[i] == cur->env_id ) arr[i] = 0;
        }
        acquire_kspinlock( &(cur->mailboxHandles.handleslock) );
        struct MailboxHandle* hh = find_handle_by_mailbox( cur, mb, hType );
        if( hh != NULL )
        {
            LIST_REMOVE( &(cur->mailboxHandles.mailbox_handles_list), hh );
            free_mailbox_handle( cur, hh );
        }
        release_kspinlock( &(cur->mailboxHandles.handleslock) );
    }
    release_kspinlock( &(mb->lk) );
    return ret;
}

int sys_ipc_broadcast(uint32 destMailboxHandle, struct Message *msg)
{
	//TODO: [PROJECT'26.IM#5] IPC#2 - [7] sys_ipc_broadcast
	//Your code is here
	//Comment the following line
	//panic("sys_ipc_broadcast() is not implemented yet...!!");

    struct Env* cur = get_cpu_proc();

    if( cur == NULL || !user_msg_ok( msg ) )
        return E_MB_INV_MSG;
    uint32 senderID = msg->senderID;
    uint32 receiverID = msg->receiverID;
    uint8 type = msg->type;
    uint16 length = 0;
    uint8 body[MSG_MAX_SIZE];
    if( type < MSG_DATA || type > MSG_SHR_MEM )
        return E_MB_INV_MSG;
    if( type == MSG_DATA )
    {
        length = msg->length;
        if( length > MSG_MAX_SIZE )
            return E_MB_INV_MSG;
        memcpy( body, msg->data, length );
    }
    if( senderID != cur->env_id || receiverID != UINT_MAX )
        return E_MB_INV_MSG;

    struct Mailbox* mb = NULL;
    int ret = ipc_get_mailbox( destMailboxHandle, &mb, MB_SENDER );
    if( ret < 0 )
        return ret;
    int idx = public_mb_index( mb );
    if( idx < 0 )
        return E_MB_NOT_EXIST;
    uint32 rids[MB_MAX_RECEIVERS];
    int nr = 0;
    acquire_kspinlock( &(mb->lk) );
    ret = public_mb_access_check( mb, idx, cur, MB_SENDER );
    if( ret == 0 )
    {
        for( int i = 0; i < MB_MAX_RECEIVERS; i++ )
        {
            if( mb->receivers[i] != 0 )
                rids[nr++] = mb->receivers[i];
        }
    }
    release_kspinlock( &(mb->lk) );
    if( ret < 0 )
        return ret;

    int failed = 0;
    for( int k = 0; k < nr; k++ )
    {
        struct Env* r = NULL;
        if( envid2env( rids[k], &r, 0 ) < 0 || r == NULL )
            continue;
        acquire_kspinlock( &(r->mailboxHandles.handleslock) );
        int isReceiver = (find_handle_by_mailbox( r, mb, MB_RECEIVER ) != NULL);
        release_kspinlock( &(r->mailboxHandles.handleslock) );
        if( !isReceiver )
            continue;
        int rslot = private_mb_slot( r );
        struct Mailbox* rmb = r->myMailBox;
        if( rslot < 0 || rmb == NULL )
        {
            failed++;
            continue;
        }

        struct Message* nm = kmalloc( sizeof( struct Message ) );
        if( nm == NULL )
        {
            failed++;
            continue;
        }
        memset( nm, 0, sizeof( struct Message ) );
        nm->senderID = senderID;
        nm->receiverID = receiverID;
        nm->type = type;
        if( type == MSG_DATA )
        {
            memcpy( nm->data, body, length );
            nm->length = length;
        }
        acquire_kspinlock( &(rmb->lk) );
        if( private_mb_live[rslot] && r->myMailBox == rmb && rmb->msgsCnt < rmb->msgsMaxCnt )
        {
            LIST_INSERT_TAIL( &(rmb->messages), nm );
            rmb->msgsCnt++;
            wakeup_one( &(rmb->blockedReceivers) );
            nm = NULL;
        }
        release_kspinlock( &(rmb->lk) );
        if( nm != NULL )
        {
            kfree( nm );
            failed++;
        }
    }

    return failed;
}
