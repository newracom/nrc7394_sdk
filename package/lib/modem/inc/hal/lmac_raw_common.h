#ifndef __LMAC_RAW_COMMON_H__
#define __LMAC_RAW_COMMON_H__

#include "umac_ieee80211_types.h"

typedef struct {
	union {
		struct {
			uint32_t page_index    : 2;
			uint32_t raw_start_aid : 11;
			uint32_t raw_end_aid   : 11;
			uint32_t padding       : 8;
		};
		uint32_t word;
	};
} __attribute__((packed)) raw_group;

typedef struct {
	union {
		struct {
			uint16_t format_ind          : 1;
			uint16_t cross_slot_boundary : 1;
			uint16_t slot_duration_count : 8;
			uint16_t number_of_slots     : 6;
		} format_ind_0;
		struct {
			uint16_t format_ind          : 1;
			uint16_t cross_slot_boundary : 1;
			uint16_t slot_duration_count : 11;
			uint16_t number_of_slots     : 3;
		} format_ind_1;
	};
} __attribute__((packed)) slot_definition;

typedef struct {
	uint8_t eid;
	uint8_t length;
	struct {
		uint8_t raw_type             : 2;
		uint8_t raw_type_options     : 2;
		uint8_t start_time_ind       : 1;
		uint8_t raw_group_ind        : 1;
		uint8_t channel_ind_presence : 1;
		uint8_t periodic_raw_ind     : 1;
	} raw_control;
	slot_definition raw_slot_def;
	uint8_t variables[0];
} __attribute__((packed)) ie_rps;

struct ret_rawinfo {
	union {
		struct {
			uint16_t format_ind          : 1;
			uint16_t not_my_group        : 1;
			uint16_t slot_duration_count : 8;
			uint16_t number_of_slots     : 6;
		} format_ind_0;
		struct {
			uint16_t format_ind          : 1;
			uint16_t not_my_group        : 1;
			uint16_t slot_duration_count : 11;
			uint16_t number_of_slots     : 3;
		} format_ind_1;
		struct {
			uint16_t enable              : 1;
			uint16_t reserved            : 15;
		} ap;
	};
} __attribute__ ((packed));

#if defined(INCLUDE_RAW_SUPPORT)
int lmac_raw_update_rps(int vif_id, ie_general *ie);
int lmac_raw_insert_rps_ie(int vif_id, ie_general *ie);
int lmac_raw_parse_rps_ie(int vif_id, ie_general *ie, bool raw_support);
bool lmac_raw_is_enabled(int vif_id);
bool lmac_raw_recovery(int vif_id, struct ret_rawinfo *ret_info);
int lmac_raw_enable(int vif_id, uint32_t force_duration);
int lmac_raw_disable(int vif_id);
int lmac_raw_init(int vif_id);
int lmac_raw_deinit(int vif_id);
#else
static inline int lmac_raw_update_rps(int vif_id, ie_general *ie) { return 0; }
static inline int lmac_raw_insert_rps_ie(int vif_id, ie_general *ie) { return 0; }
static inline int lmac_raw_parse_rps_ie(int vif_id, ie_general *ie, bool raw_support) { return 0; }
static inline bool lmac_raw_is_enabled(int vif_id) { return false; }
static inline bool lmac_raw_recovery(int vif_id, struct ret_rawinfo *ret_info) { return true; }
static inline int lmac_raw_enable(int vif_id, uint32_t force_duration) { return -1; }
static inline int lmac_raw_disable(int vif_id) { return -1; }
static inline int lmac_raw_init(int vif_id) { return -1; }
static inline int lmac_raw_deinit(int vif_id) { return -1; }
#endif

#endif // __LMAC_RAW_COMMON_H__
