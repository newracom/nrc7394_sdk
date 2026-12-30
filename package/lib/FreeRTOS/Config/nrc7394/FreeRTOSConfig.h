/*
 * FreeRTOS Kernel V10.0.0
 * Copyright (C) 2017 Amazon.com, Inc. or its affiliates.  All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
 * the Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software. If you wish to use our Amazon
 * FreeRTOS name, please do so in a fair use way that does not cause confusion.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
 * FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
 * COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * http://www.FreeRTOS.org
 * http://aws.amazon.com/freertos
 *
 * 1 tab == 4 spaces!
 */


#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/*-----------------------------------------------------------
 * Application specific definitions.
 *
 * These definitions should be adjusted for your particular hardware and
 * application requirements.
 *
 * THESE PARAMETERS ARE DESCRIBED WITHIN THE 'CONFIGURATION' SECTION OF THE
 * FreeRTOS API DOCUMENTATION AVAILABLE ON THE FreeRTOS.org WEB SITE.
 *
 * See http://www.freertos.org/a00110.html.
 *----------------------------------------------------------*/

/* Ensure stdint is only used by the compiler, and not the assembler. */
//KJW - test
#if 1 //def __ICCARM__
	#include <stdint.h>
//	extern uint32_t SystemCoreClock;
#endif

#define configUSE_PREEMPTION			1
#define configUSE_IDLE_HOOK				0
#define configUSE_TICK_HOOK				0
#define configCPU_CLOCK_HZ				( 32000000 )
#define configTICK_RATE_HZ				( ( TickType_t ) 1000 )
#define configMAX_PRIORITIES			( 32 )
#define configMINIMAL_STACK_SIZE		( ( unsigned short ) 512 )
#define configMAX_TASK_NAME_LEN			( 32 )
#define configUSE_TRACE_FACILITY		1
#define configUSE_16_BIT_TICKS			0
#define configIDLE_SHOULD_YIELD			1
#define configUSE_MUTEXES				1
#define configQUEUE_REGISTRY_SIZE		8

/* README: yj.kim 07/01/19
 * If It detects stack overflow, it calls vApplicationStackOverflowHook
 * - 1: Stack Point Max
 * - 2: Known pattern
 */
#define configCHECK_FOR_STACK_OVERFLOW	2
#define configUSE_RECURSIVE_MUTEXES		1
/* An application that defines vApplicationMallocFailedHook() may set it to 1. */
#ifndef configUSE_MALLOC_FAILED_HOOK
#define configUSE_MALLOC_FAILED_HOOK	0
#endif
#define configUSE_APPLICATION_TASK_TAG	0
#define configUSE_COUNTING_SEMAPHORES	1
#define configGENERATE_RUN_TIME_STATS	1
#define configUSE_TASK_NOTIFICATIONS	1
#define configRECORD_STACK_HIGH_ADDRESS 1

#define configMAX_SYSCALL_INTERRUPT_PRIORITY 	0x10

/* Co-routine definitions. */
#define configUSE_CO_ROUTINES 			0
#define configMAX_CO_ROUTINE_PRIORITIES ( 2 )

/* Software timer definitions. */
#if defined(LMAC_TEST)
#define configUSE_TIMERS				0
#else
#define configUSE_TIMERS				1
#define configTIMER_TASK_PRIORITY		( 30 )
#define configTIMER_QUEUE_LENGTH		5
#define configTIMER_TASK_STACK_DEPTH	( 1024 )
#endif

/* Set the following definitions to 1 to include the API function, or zero
to exclude the API function. */
#define INCLUDE_vTaskPrioritySet		1
#define INCLUDE_uxTaskPriorityGet		1
#define INCLUDE_vTaskDelete				1
#define INCLUDE_vTaskCleanUpResources	1
#define INCLUDE_vTaskSuspend			1
#define INCLUDE_vTaskDelayUntil			1
#define INCLUDE_vTaskDelay				1
#define	INCLUDE_xTaskGetHandle			1
#define INCLUDE_xTaskAbortDelay			1
#define INCLUDE_xTaskGetCurrentTaskHandle 1
#define INCLUDE_xSemaphoreGetMutexHolder	1
#define INCLUDE_uxTaskGetStackHighWaterMark 1
#if (configUSE_TIMERS == 1)
	#define INCLUDE_xTimerPendFunctionCall	1
#endif

/* Normal assert() semantics without relying on the provision of an assert.h
header file. system_fatal_stop() keeps interrupts masked and resets a USER
build (system/system_common.c). */
extern void _util_trace_stack_dump(void*, const char *, uint32_t);
extern void system_fatal_stop(void) __attribute__((noreturn));
#define configASSERT( x ) if( ( x ) == 0 ) { taskDISABLE_INTERRUPTS(); _util_trace_stack_dump(NULL, __func__, __LINE__); system_fatal_stop(); }

#if 0
/* Definitions that map the FreeRTOS port interrupt handlers to their CMSIS
standard names - or at least those used in the unmodified vector table. */
#define vPortSVCHandler SVC_Handler
#define xPortPendSVHandler PendSV_Handler
#define xPortSysTickHandler SysTick_Handler
#endif
#define configSUPPORT_STATIC_ALLOCATION		1
#define configSUPPORT_DYNAMIC_ALLOCATION 	1
#define configAPPLICATION_ALLOCATED_HEAP    0

#define configUSE_STATS_FORMATTING_FUNCTIONS 1

/* The priority for the task that unblocked by the MAC interrupt to process
received packets. */
#if defined (INCLUDE_NEW_TASK_ARCH)
#define NRC_TASK_PRIORITY	( configMAX_PRIORITIES - 3 ) //29
#else
#define NRC_TASK_PRIORITY	( configMAX_PRIORITIES - 2 ) //30
#endif //#if defined (NEW_TASK_ARCH)
#define NRC_TASK_STACK_SIZE 	(2048 / sizeof(StackType_t))

/* The priority of the task that runs the lwIP stack. */
#define LWIP_TASK_PRIORITY	( configMAX_PRIORITIES - 3 ) //29
#define LWIP_TASK_STACK_SIZE	( 2048 )

#if defined (INCLUDE_NEW_TASK_ARCH)
#define LWIP_IPERF_TASK_PRIORITY	( configMAX_PRIORITIES - 3) //29
#else
#define LWIP_IPERF_TASK_PRIORITY	( configMAX_PRIORITIES - 5 ) //27
#endif //#if defined (INCLUDE_NEW_TASK_ARCH)
#define LWIP_IPERF_TASK_STACK_SIZE	( 2048 )

#define LWIP_PING_TASK_PRIORITY	( 3 )
#define LWIP_PING_TASK_STACK_SIZE	( 1024 )

/* The priority of the task that runs the test task */
#define TEST_TASK_PRIORITY	( 2 )
#define TEST_TASK_STACK_SIZE 	(1024 / sizeof(StackType_t))

/* The priority of the wlan_manager task */
#if defined (INCLUDE_NEW_TASK_ARCH)
#define WLAN_MANAGER_TASK_PRIORITY	NRC_TASK_PRIORITY
#else
#define WLAN_MANAGER_TASK_PRIORITY	NRC_TASK_PRIORITY-1
#endif //#if defined (INCLUDE_NEW_TASK_ARCH)
#define WLAN_MANAGER_STACK_SIZE	( 4096 )

#define configUSE_STREAM_BUFFERS 1

#endif /* FREERTOS_CONFIG_H */
