#ifndef __NRC_PS_TYPE_H__
#define __NRC_PS_TYPE_H__

#define PS_SIG_A    0x13579bdf
#define PS_SIG_B    0x2468ace0

#define PS_SIG_C    0x636f6e6e
#define PS_SIG_D    0x72656376

enum ps_event {
	PS_EVT_COLDBOOT,
	PS_EVT_BEFORE_DEEPSLEEP,
	PS_EVT_WAKEUP_DEEPSLEEP,
	PS_EVT_BEFORE_WAKEUP,       /* UCODE only */
	PS_EVT_BEFORE_MODEMSLEEP,
	PS_EVT_WAKEUP_MODEMSLEEP,
#if defined(W_DISABLE_GPIO_PIN)
	PS_EVT_CHECK_W_DISABLE,
#endif
#if defined(INCLUDE_TWT_SUPPORT)
	PS_EVT_TWT_SERVICE,
	PS_EVT_TWT_QUIET,
#endif
	PS_EVT_MAX
};

enum ps_ucode_wake_reason {
	PS_WAKE_NONTIM,
	PS_WAKE_RX_UNICAST,
	PS_WAKE_RX_BROADCAST,
	PS_WAKE_EXT_INT_0,
	PS_WAKE_EXT_INT_1,
	PS_WAKE_EXT_INT_2,
	PS_WAKE_EXT_INT_3,
	PS_WAKE_BROADCAST_FOTA,
	PS_WAKE_BEACON_LOSS,		//8 abnormal
	PS_WAKE_INVALID_RET_INFO,	//9 abnormal
	PS_WAKE_RTC_TIMEOUT,
	PS_WAKE_HSPI,
	PS_WAKE_USR_TIMER, //12 timer set by user
	PS_WAKE_WOWLAN,
	PS_WAKE_RX_NDP_PAGING,
	PS_WAKE_RSN_MAX, //15
};

enum ps_ucode_wake_source {
	PS_WAKE_SRC_DTIM,
	PS_WAKE_SRC_TBTT,
	PS_WAKE_SRC_LI,
	PS_WAKE_SRC_USER_VAL,
};

enum sys_operation {
	SYS_OPER_FW,
	SYS_OPER_UCODE,
	SYS_OPER_MAX
};
#define WKUP_SRC_RTC     (0x00000001L << 0)
#define WKUP_SRC_GPIO    (0x00000001L << 1)
#define WKUP_SRC_HSPI    (0x00000001L << 2)
#define WKUP_SRC_MAX (3)

typedef enum {
	POWER_SAVE_MODEM_SLEEP_MODE,
	POWER_SAVE_DEEP_SLEEP_MODE,
	POWER_SAVE_NONE_SLEEP_MODE
} POWER_SAVE_SLEEP_MODE;

typedef enum {
	POWER_SAVE_NON_TIM,
	POWER_SAVE_TIM
} POWER_SAVE_TIM_MODE;

#define ATTR_RETENTION_INFO		__attribute__((section(".retention_info")))
/* Bytes of the RETENTION_INFO region of the nrc7394 standalone linker scripts
 * (system/nrc7394/cm3_standalone_xip*.ld: LENGTH = 17K - UCODE_HDR_SIZE 16).
 * nrc_ps_api.c asserts struct retention_info fits; tool/nullapp_check.py
 * fails when a map's RETENTION_INFO length differs from this. */
#define RETENTION_INFO_LEN		(17 * 1024 - 16)

/* function prototype for scheduled callbacks */
typedef void (*scheduled_callback)();
#if defined (INCLUDE_PS_SCHEDULE)
#define NET_INIT_IS_SET(s, i)   (((s)->net_init_mask >> (i)) & 0x1u)
#define NET_INIT_ASSIGN(s, idx, val)           \
    do {                                       \
        if (val)                               \
            (s)->net_init_mask |=  (1u << (idx)); \
        else                                   \
            (s)->net_init_mask &= ~(1u << (idx)); \
    } while (0)

//65B
#define MAX_PS_SCHEDULES 4
/* data structure to support regularly scheduled deep sleep */
/* The data structure supports up to 4 individual callbacks with different durations */
struct ret_schedule_info {
	/* The durations for individual schedules */
	uint32_t duration[MAX_PS_SCHEDULES];
	/* function pointer to callbacks */
	scheduled_callback callback[MAX_PS_SCHEDULES];
	/* time indication when the callback started */
	uint32_t processed_at[MAX_PS_SCHEDULES];
	/* Whether the callback will require network support */
	scheduled_callback gpio_callback;
	uint64_t next_wakeup;
	uint8_t  net_init_mask;
	/* next scheduled bitmap */
	uint8_t next_schedule:4;
	/* number of scheduled callbacks configured */
	uint8_t scheduled:3;
	/* Whether the wake up after GPIO interrupt requires network support */
	uint8_t gpio_net_init:1;
	uint16_t magic;				/* valid when PS_SCHEDULE_MAGIC */
} __attribute__ ((packed));
#define RET_SCHEDULE_INFO_SIZE sizeof(struct ret_schedule_info)
/* Bump this when the struct above changes, so an older FW's bytes are rejected. */
#define PS_SCHEDULE_MAGIC 0x7394
#endif /* INCLUDE_PS_SCHEDULE */

#endif /*__NRC_PS_TYPE_H__*/
