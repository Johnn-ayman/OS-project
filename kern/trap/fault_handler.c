/*
 * fault_handler.c
 *
 *  Created on: Oct 12, 2022
 *      Author: HP
 */

#include "trap.h"
#include <kern/proc/user_environment.h>
#include <kern/cpu/sched.h>
#include <kern/cpu/cpu.h>
#include <kern/disk/pagefile_manager.h>
#include <kern/mem/memory_manager.h>
#include <kern/mem/kheap.h>

//2014 Test Free(): Set it to bypass the PAGE FAULT on an instruction with this length and continue executing the next one
// 0 means don't bypass the PAGE FAULT
uint8 bypassInstrLength = 0;

//===============================
// REPLACEMENT STRATEGIES
//===============================
//2020
void setPageReplacmentAlgorithmLRU(int LRU_TYPE)
{
	assert(LRU_TYPE == PG_REP_LRU_TIME_APPROX || LRU_TYPE == PG_REP_LRU_LISTS_APPROX);
	_PageRepAlgoType = LRU_TYPE ;
}
void setPageReplacmentAlgorithmCLOCK(){_PageRepAlgoType = PG_REP_CLOCK;}
void setPageReplacmentAlgorithmFIFO(){_PageRepAlgoType = PG_REP_FIFO;}
void setPageReplacmentAlgorithmModifiedCLOCK(){_PageRepAlgoType = PG_REP_MODIFIEDCLOCK;}
/*2018*/ void setPageReplacmentAlgorithmDynamicLocal(){_PageRepAlgoType = PG_REP_DYNAMIC_LOCAL;}
/*2021*/ void setPageReplacmentAlgorithmNchanceCLOCK(int PageWSMaxSweeps){_PageRepAlgoType = PG_REP_NchanceCLOCK;  page_WS_max_sweeps = PageWSMaxSweeps;}
/*2024*/ void setFASTNchanceCLOCK(bool fast){ FASTNchanceCLOCK = fast; };
/*2025*/ void setPageReplacmentAlgorithmOPTIMAL(){ _PageRepAlgoType = PG_REP_OPTIMAL; };

//2020
uint32 isPageReplacmentAlgorithmLRU(int LRU_TYPE){return _PageRepAlgoType == LRU_TYPE ? 1 : 0;}
uint32 isPageReplacmentAlgorithmCLOCK(){if(_PageRepAlgoType == PG_REP_CLOCK) return 1; return 0;}
uint32 isPageReplacmentAlgorithmFIFO(){if(_PageRepAlgoType == PG_REP_FIFO) return 1; return 0;}
uint32 isPageReplacmentAlgorithmModifiedCLOCK(){if(_PageRepAlgoType == PG_REP_MODIFIEDCLOCK) return 1; return 0;}
/*2018*/ uint32 isPageReplacmentAlgorithmDynamicLocal(){if(_PageRepAlgoType == PG_REP_DYNAMIC_LOCAL) return 1; return 0;}
/*2021*/ uint32 isPageReplacmentAlgorithmNchanceCLOCK(){if(_PageRepAlgoType == PG_REP_NchanceCLOCK) return 1; return 0;}
/*2021*/ uint32 isPageReplacmentAlgorithmOPTIMAL(){if(_PageRepAlgoType == PG_REP_OPTIMAL) return 1; return 0;}

//===============================
// PAGE BUFFERING
//===============================
void enableModifiedBuffer(uint32 enableIt){_EnableModifiedBuffer = enableIt;}
uint8 isModifiedBufferEnabled(){  return _EnableModifiedBuffer ; }

void enableBuffering(uint32 enableIt){_EnableBuffering = enableIt;}
uint8 isBufferingEnabled(){  return _EnableBuffering ; }

void setModifiedBufferLength(uint32 length) { _ModifiedBufferLength = length;}
uint32 getModifiedBufferLength() { return _ModifiedBufferLength;}

//===============================
// FAULT HANDLERS
//===============================

//==================
// [0] INIT HANDLER:
//==================
void fault_handler_init()
{
	//setPageReplacmentAlgorithmLRU(PG_REP_LRU_LISTS_APPROX);
	setPageReplacmentAlgorithmFIFO();
}
//==================
// [1] MAIN HANDLER:
//==================
/*2022*/
uint32 last_eip = 0;
uint32 before_last_eip = 0;
uint32 last_fault_va = 0;
uint32 before_last_fault_va = 0;
int8 num_repeated_fault  = 0;
extern uint32 sys_calculate_free_frames() ;

struct Env* last_faulted_env = NULL;
void fault_handler(struct Trapframe *tf)
{
	/******************************************************/
	// Read processor's CR2 register to find the faulting address
	uint32 fault_va = rcr2();
	//cprintf("************Faulted VA = %x************\n", fault_va);
	//	print_trapframe(tf);
	/******************************************************/

	//If same fault va for 3 times, then panic
	//UPDATE: 3 FAULTS MUST come from the same environment (or the kernel)
	struct Env* cur_env = get_cpu_proc();

	if (last_fault_va == fault_va && last_faulted_env == cur_env)
	{
		num_repeated_fault++ ;
		if (num_repeated_fault == 3)
		{
			print_trapframe(tf);
			panic("Failed to handle fault! fault @ at va = %x from eip = %x causes va (%x) to be faulted for 3 successive times\n", before_last_fault_va, before_last_eip, fault_va);
		}
	}
	else
	{
		before_last_fault_va = last_fault_va;
		before_last_eip = last_eip;
		num_repeated_fault = 0;
	}
	last_eip = (uint32)tf->tf_eip;
	last_fault_va = fault_va ;
	last_faulted_env = cur_env;
	/******************************************************/

	//2017: Check stack overflow for Kernel
	int userTrap = 0;
	if ((tf->tf_cs & 3) == 3) {
		userTrap = 1;
	}

	if (!userTrap)
	{
		struct CpuInfo* c = mycpu();
		//cprintf("trap from KERNEL\n");
		if (cur_env && fault_va >= (uint32)cur_env->kstack && fault_va < (uint32)cur_env->kstack + PAGE_SIZE)
			panic("User Kernel Stack: overflow exception!");
		else if (fault_va >= (uint32)c->stack && fault_va < (uint32)c->stack + PAGE_SIZE)
			panic("Sched Kernel Stack of CPU #%d: overflow exception!", c - cpus);
#if USE_KHEAP
		if (fault_va >= KERNEL_HEAP_MAX)
			panic("Kernel: heap overflow exception!");
#endif
	}
	//2017: Check stack underflow for User
	else
	{
		//cprintf("trap from USER\n");
		if (fault_va >= USTACKTOP && fault_va < USER_TOP)
			panic("User: stack underflow exception!");
	}

	//get a pointer to the environment that caused the fault at runtime
	struct Env* faulted_env = cur_env;
	if (faulted_env == NULL)
	{
		cprintf("\nFaulted VA = %x\n", fault_va);
		print_trapframe(tf);
		panic("faulted env == NULL!");
	}
	//check the faulted address, is it a table or not ?
	//If the directory entry of the faulted address is NOT PRESENT then
	if ( (faulted_env->env_page_directory[PDX(fault_va)] & PERM_PRESENT) != PERM_PRESENT)
	{
		// we have a table fault =============================================================
		//		cprintf("[%s] user TABLE fault va %08x\n", curenv->prog_name, fault_va);
		//		print_trapframe(tf);

		faulted_env->tableFaultsCounter ++ ;

		//cprintf("table fault @va = %x, from env %s - %d\n", fault_va, faulted_env->prog_name, faulted_env->env_id);
		//print_trapframe(tf);

		table_fault_handler(faulted_env, fault_va);
	}
	else
	{
		if (userTrap)
		{
			/*============================================================================================*/
			//TODO: [PROJECT'26.GM#3] FAULT HANDLER I - [11] Check for invalid pointers
			//(e.g. pointing to unmarked user heap page, kernel or wrong access rights),
			//your code is here

            int badPerm_john = pt_get_page_permissions(faulted_env->env_page_directory, fault_va);
            if (CHECK_IF_KERNEL_ADDRESS(fault_va) ||
                (fault_va >= USER_HEAP_START && fault_va < USER_HEAP_MAX && (badPerm_john & PERM_UHPAGE) == 0) ||
                ((badPerm_john & PERM_PRESENT) && !(badPerm_john & PERM_WRITEABLE))) {
                env_exit();
            }


			/*============================================================================================*/
		}

		/*2022: Check if fault due to Access Rights */
		int perms = pt_get_page_permissions(faulted_env->env_page_directory, fault_va);
		if (perms & PERM_PRESENT)
			panic("Page @va=%x is exist! page fault due to violation of ACCESS RIGHTS\n", fault_va) ;
		/*============================================================================================*/

		// we have normal page fault =============================================================
		faulted_env->pageFaultsCounter ++ ;

//		cprintf("[%08s] user PAGE fault va %08x\n", faulted_env->prog_name, fault_va);
//		cprintf("\nPage working set BEFORE fault handler...\n");
//		env_page_ws_print(faulted_env);
		//int ffb = sys_calculate_free_frames();

		if(isBufferingEnabled())
		{
			__page_fault_handler_with_buffering(faulted_env, fault_va);
		}
		else
		{
			page_fault_handler(faulted_env, fault_va);
		}

		//2026: IF SUCCESSFULLY HANDLE THE FAULT, RESET THE REPETITION VALUE (Bug is handled el7 :))
		//To avoid considering 3 successive SUCCESSFUL faults on same page as an error
		{
			num_repeated_fault = 0;
			last_eip = 0;
			before_last_eip = 0;
			last_fault_va = 0;
			before_last_fault_va = 0;
		}
//		cprintf("\nPage working set AFTER fault handler...\n");
//		env_page_ws_print(faulted_env);
		//		int ffa = sys_calculate_free_frames();
		//		cprintf("fault handling @%x: difference in free frames (after - before = %d)\n", fault_va, ffa - ffb);
	}

	/*************************************************************/
	//Refresh the TLB cache
	tlbflush();
	/*************************************************************/
}


//=========================
// [2] TABLE FAULT HANDLER:
//=========================
void table_fault_handler(struct Env * curenv, uint32 fault_va)
{
	//cprintf("table_fault_handler @%x\n", fault_va);
	//panic("table_fault_handler() is not implemented yet...!!");
	//Check if it's a stack page
	uint32* ptr_table;
#if USE_KHEAP
	{
		ptr_table = create_page_table(curenv->env_page_directory, (uint32)fault_va);
	}
#else
	{
		__static_cpt(curenv->env_page_directory, (uint32)fault_va, &ptr_table);
	}
#endif
}

//=========================
// [3] PAGE FAULT HANDLER:
//=========================
/* Calculate the number of page faults according th the OPTIMAL replacement strategy
 * Given:
 * 	1. Initial Working Set List (that the process started with)
 * 	2. Max Working Set Size
 * 	3. Page References List (contains the stream of referenced VAs till the process finished)
 *
 * 	IMPORTANT: This function SHOULD NOT change any of the given lists
 */
int get_optimal_num_faults(struct WS_List *initWorkingSet, int maxWSSize, struct PageRef_List *pageReferences)
{
	panic("get_optimal_num_faults() is not implemented yet...!!");
}

#if USE_KHEAP

static void wsKickOut_john(struct Env *kickEnv_john, struct WorkingSetElement *kickElem_john) {
    uint32 kickVA_john = kickElem_john->virtual_address;
    if (pt_get_page_permissions(kickEnv_john->env_page_directory, kickVA_john) & PERM_MODIFIED) {
        uint32 *kickTbl_john = NULL;
        struct FrameInfo *kickFrm_john = get_frame_info(kickEnv_john->env_page_directory, kickVA_john, &kickTbl_john);
        pf_update_env_page(kickEnv_john, kickVA_john, kickFrm_john);
    }
    unmap_frame(kickEnv_john->env_page_directory, kickVA_john);
}

static void wsBringIn_john(struct Env *inEnv_john, uint32 inVA_john) {
    struct FrameInfo *inFrm_john = NULL;
    allocate_frame(&inFrm_john);
    map_frame(inEnv_john->env_page_directory, inFrm_john, inVA_john, PERM_USER | PERM_WRITEABLE);

    int inRes_john = pf_read_env_page(inEnv_john, (void *)inVA_john);
    if (inRes_john == E_PAGE_NOT_EXIST_IN_PF) {
        if ((inVA_john >= USER_HEAP_START && inVA_john < USER_HEAP_MAX) || (inVA_john >= USTACKBOTTOM && inVA_john < USTACKTOP)) {
            memset((void *)inVA_john, 0, PAGE_SIZE);
        } else {
            unmap_frame(inEnv_john->env_page_directory, inVA_john);
            env_exit();
        }
    }
}

static void lruDemote_john(struct Env *demEnv_john) {
    uint32 actCap_john = demEnv_john->page_WS_max_size - demEnv_john->page_2nd_WS_size;
    if (LIST_SIZE(&(demEnv_john->page_WS_active_list)) >= actCap_john) {
        struct WorkingSetElement *demElem_john = LIST_LAST(&(demEnv_john->page_WS_active_list));
        LIST_REMOVE(&(demEnv_john->page_WS_active_list), demElem_john);
        pt_set_page_permissions(demEnv_john->env_page_directory, demElem_john->virtual_address, 0, PERM_PRESENT);
        LIST_INSERT_HEAD(&(demEnv_john->page_WS_second_list), demElem_john);
    }
}

static int lruRescue_john(struct Env *resEnv_john, uint32 resVA_john) {
    struct WorkingSetElement *resElemIt_john = NULL;
    LIST_FOREACH(resElemIt_john, &(resEnv_john->page_WS_second_list), WorkingSetElement) {
        if (ROUNDDOWN(resElemIt_john->virtual_address, PAGE_SIZE) == resVA_john) {
            LIST_REMOVE(&(resEnv_john->page_WS_second_list), resElemIt_john);
            lruDemote_john(resEnv_john);
            pt_set_page_permissions(resEnv_john->env_page_directory, resVA_john, PERM_PRESENT, 0);
            LIST_INSERT_HEAD(&(resEnv_john->page_WS_active_list), resElemIt_john);
            return 1;
        }
    }
    return 0;
}
#endif

void page_fault_handler(struct Env * faulted_env, uint32 fault_va)
{
#if USE_KHEAP
	struct WorkingSetElement *victimWSElement = NULL;
	uint32 activeWSSize = LIST_SIZE(&(faulted_env->page_WS_active_list));
	uint32 secondWSSize = LIST_SIZE(&(faulted_env->page_WS_second_list));
#else
	int iWS =faulted_env->page_last_WS_index;
	uint32 activeWSSize = env_page_ws_get_size(faulted_env);
#endif
	if(activeWSSize + secondWSSize < (faulted_env->page_WS_max_size))
	{
		if(isPageReplacmentAlgorithmFIFO())
		{
			//TODO: [PROJECT'26.GM#3] FAULT HANDLER I - [12] Placement
			//Your code is here
			//Comment the following line
			//panic("page_fault_handler().FIFO PLACEMENT is not implemented yet...!!");

            uint32 plcVA_john = ROUNDDOWN(fault_va, PAGE_SIZE);
            struct FrameInfo *plcFrm_john = NULL;
            allocate_frame(&plcFrm_john);
            map_frame(faulted_env->env_page_directory, plcFrm_john, plcVA_john, PERM_USER | PERM_WRITEABLE);
            int plcRes_john = pf_read_env_page(faulted_env, (void *)plcVA_john);
            if (plcRes_john == E_PAGE_NOT_EXIST_IN_PF) {
                if ((plcVA_john >= USER_HEAP_START && plcVA_john < USER_HEAP_MAX) || (plcVA_john >= USTACKBOTTOM && plcVA_john < USTACKTOP)) {
                    memset((void *)plcVA_john, 0, PAGE_SIZE);
                } else {
                    unmap_frame(faulted_env->env_page_directory, plcVA_john);
                    env_exit();
                }
            }
            struct WorkingSetElement *plcElem_john = env_page_ws_list_create_element(faulted_env, plcVA_john);
            LIST_INSERT_TAIL(&(faulted_env->page_WS_active_list), plcElem_john);
            if (LIST_SIZE(&(faulted_env->page_WS_active_list)) == faulted_env->page_WS_max_size) {
                faulted_env->page_last_WS_element = LIST_FIRST(&(faulted_env->page_WS_active_list));
            } else {
                faulted_env->page_last_WS_element = NULL;
            }
		}
		else if(isPageReplacmentAlgorithmLRU(PG_REP_LRU_LISTS_APPROX))
		{
			//TODO: [PROJECT'26.IM#1] FAULT HANDLER II - [2] LRU Placement
			//Your code is here
			//Comment the following line
			//panic("page_fault_handler().LRU PLACEMENT is not implemented yet...!!");

            uint32 lruPlcVA_john = ROUNDDOWN(fault_va, PAGE_SIZE);
            if (!lruRescue_john(faulted_env, lruPlcVA_john)) {
                lruDemote_john(faulted_env);
                wsBringIn_john(faulted_env, lruPlcVA_john);
                struct WorkingSetElement *lruPlcElem_john = env_page_ws_list_create_element(faulted_env, lruPlcVA_john);
                LIST_INSERT_HEAD(&(faulted_env->page_WS_active_list), lruPlcElem_john);
            }
		}
	}
	else
	{
		if (isPageReplacmentAlgorithmFIFO())
		{
			//TODO: [PROJECT'26.IM#1] FAULT HANDLER II - [1] FIFO Replacement
			//Your code is here
			//Comment the following line
			//panic("page_fault_handler().FIFO REPLACEMENT is not implemented yet...!!");
            uint32 repVA_john = ROUNDDOWN(fault_va, PAGE_SIZE);
            victimWSElement = LIST_FIRST(&(faulted_env->page_WS_active_list));

            LIST_REMOVE(&(faulted_env->page_WS_active_list), victimWSElement);
            wsKickOut_john(faulted_env, victimWSElement);
            kfree(victimWSElement);
            wsBringIn_john(faulted_env, repVA_john);
            struct WorkingSetElement *repElem_john = env_page_ws_list_create_element(faulted_env, repVA_john);
            LIST_INSERT_TAIL(&(faulted_env->page_WS_active_list), repElem_john);
            faulted_env->page_last_WS_element = LIST_FIRST(&(faulted_env->page_WS_active_list));
		}
		else if (isPageReplacmentAlgorithmLRU(PG_REP_LRU_LISTS_APPROX))
		{
			//TODO: [PROJECT'26.IM#1] FAULT HANDLER II - [3] LRU Replacement
			//Your code is here
			//Comment the following line
			//panic("page_fault_handler().LRU REPLACEMENT is not implemented yet...!!");

            uint32 lruRepVA_john = ROUNDDOWN(fault_va, PAGE_SIZE);
            if (!lruRescue_john(faulted_env, lruRepVA_john)) {
                victimWSElement = LIST_LAST(&(faulted_env->page_WS_second_list));
                if (victimWSElement == NULL)
                    panic("page_fault_handler: LRU replacement with an empty 2nd list (page_2nd_WS_size = %d)", faulted_env->page_2nd_WS_size);
                LIST_REMOVE(&(faulted_env->page_WS_second_list), victimWSElement);
                wsKickOut_john(faulted_env, victimWSElement);
                kfree(victimWSElement);
                lruDemote_john(faulted_env);

                wsBringIn_john(faulted_env, lruRepVA_john);
                struct WorkingSetElement *lruRepElem_john = env_page_ws_list_create_element(faulted_env, lruRepVA_john);
                LIST_INSERT_HEAD(&(faulted_env->page_WS_active_list), lruRepElem_john);
            }
		}
	}

}

void __page_fault_handler_with_buffering(struct Env * curenv, uint32 fault_va)
{
	panic("this function is not required...!!");
}



