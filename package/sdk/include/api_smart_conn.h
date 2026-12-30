#ifndef __WIFI_SMART_CONNECTION__
#define __WIFI_SMART_CONNECTION__

/*
 * Two Smart Connections, one chosen at build time (make CONFIG_SMART_CONN,
 * sdk/api/module.mk): y (the default only with NRC_V13_SET) is v1.3's
 * IP-based one, sdk/api/api_smart_conn.c, and this header then has v1.3's
 * API exactly; 2 (the default in a WSIO build with the tree service - one
 * of WSIO's L2 alone has none unless asked - and in a build with lwIP or the
 * user library; n with CONFIG_ONLY_AP) is the AID-path one, sdk/api/smart_conn/,
 * INCLUDE_SMART_CONN, whose API follows the #else. The two do not
 * interoperate (different vendor IE): one network, one kind.
 */
#if !defined(INCLUDE_SMART_CONN)

#include <stdint.h>
#include "nrc_types.h"

#define SC_BSSID_LEN 6
#define SC_MAX_NODES 64

/* External structure for neighbor info (without ip_bitmap) */
typedef struct smart_connection_neighbor_info {
	int8_t current_hop;
	uint8_t bssid[SC_BSSID_LEN];
	int8_t rssi;
} smart_connection_neighbor_info_t;

/* External structure for blacklist info */
typedef struct smart_connection_blacklist_info {
	uint8_t conn_cnt;
	uint8_t bssid[SC_BSSID_LEN];
	uint64_t last_conn_time;
} smart_connection_blacklist_info_t;

typedef enum smart_connection_role {
	SC_ROLE_UNDEFINED = -1,
	SC_ROLE_ROOT,
	SC_ROLE_ROAMER
} smart_connection_role_t;

typedef struct smart_connection_param {
	int vif;                    	// Station VIF ID
	int ip_idx;                 	// IP interface index (IP address as a loop detection ID is important)
	smart_connection_role_t role;   // Role of the device (ROOT or ROAMER)
	uint16_t scan_interval;     	// Scan interval (sec)
	uint16_t scan_duration;     	// Scan duration (sec)
	uint32_t roam_conn_timeout;		// Connection timeout (ms)
	int8_t sig_margin;          	// Required signal improvement over current (dBm)
	int8_t sig_min;             	// Minimum signal strength to consider (dBm)
	uint32_t vendor_oui;        	// OUI for vendor IE
	uint8_t vendor_subcmd;      	// Subcommand for vendor IE
} smart_connection_param_t;

nrc_err_t start_smart_connection(smart_connection_param_t *new_param);
nrc_err_t stop_smart_connection(void);
int8_t get_current_hop(void);
int8_t get_neighbor_count(void);
int8_t get_blacklist_count(void);

/**
 * @brief Get the stored neighbor list (snapshot from last scan)
 * @param list Output array to store neighbor info
 * @param max_count Maximum number of entries to copy
 * @return Number of entries copied
 */
int smart_connection_get_neighbor_list(smart_connection_neighbor_info_t *list, int max_count);

/**
 * @brief Get the current blacklist
 * @param list Output array to store blacklist info
 * @param max_count Maximum number of entries to copy
 * @return Number of entries copied
 */
int smart_connection_get_blacklist(smart_connection_blacklist_info_t *list, int max_count);

#else /* INCLUDE_SMART_CONN: the AID-path Smart Connection */

#include <stdint.h>
#include <stdbool.h>
#include "nrc_types.h"

/*
 * Smart Connection: self-forming 802.11ah tree. Every node advertises, in its
 * SoftAP beacon, the position it offers to children; a roamer picks the best
 * parent from those advertisements.
 *
 * Loop prevention works on the AID path: the beacon carries the AIDs from the
 * root down - each hop's AID at its own parent - ending with the advertiser's.
 * An AID is unique only under one parent, so the test is a prefix, not a
 * search: a candidate whose path starts with ours sits in our own subtree
 * (rules R1-R4 in api_smart_conn.c). A node has a path the moment it is
 * associated; nothing has to number it first.
 *
 * On-wire vendor-IE payload, after the OUI(3) + subcmd(1) header:
 *
 *   u8  ver             SC_IE_VERSION. The parser drops every other version,
 *                       and older builds drop this one: 0xA3..0xA6 were
 *                       earlier node-ID and AID path formats, and the
 *                       formats before them began with the hop byte
 *   s8  hop             -1 unknown / not a usable parent, 0 root
 *   u8  root_bssid[6]   root's SoftAP MAC (root: own MAC)
 *   u8  depth           number of path entries
 *   u8  path[depth]     AIDs below the root, root's child first, ending with
 *                       the advertiser's own AID at its parent (the root
 *                       advertises depth 0)
 *   s8  path_q          quality of the weakest link on the path to the root
 *   u8  ext[4]          the slots of the services above (the SDK's
 *                       own services register them): ext[0] the WSIO
 *                       tree's N, ext[1] reserved 0 (the policy byte of
 *                       deployed 0xA7 nodes: none), ext[2..3] its path
 *                       epoch; carried, not read. A slot nobody
 *                       registered is 0, "nothing". An IE two bytes
 *                       shorter (an older 0xA7 node's, no epoch) is taken
 *                       with ext[2..3] 0.
 *                       Nothing else travels down the tree: the discovery
 *                       mode, the Rescue Probe, the relay beacon off and
 *                       its window are every node's own settings.
 *
 * => exactly SC_IE_FIXED_LEN + depth bytes, or 2 fewer (no epoch); any
 * other length is not taken.
 *
 * Not compatible with the IP-based Smart Connection of nrc7394-release-sdk
 * v1.3 (payload: s8 hop, u8 bssid[6], u8 ip_bitmap[32] = 39 bytes). The two
 * never mistake each other's IE for their own - that one begins with the hop
 * byte (0xFF or 0..64), never SC_IE_VERSION, so this parser drops it (logged
 * once); v1.3 needs 39 payload bytes, more than this IE has below a depth of
 * 25 - but neither can use the other as a parent either: a tree must run one
 * firmware generation, upgraded all at once.
 *
 * make CONFIG_SMART_CONN = 2 compiles it (sdk/api/module.mk; the default in a
 * WSIO build, an application with an IP stack can set it); it needs no IP. A
 * WSIO build (CONFIG_WSIO=y, which brings the WSIO SDK) also feeds
 * the WSIO tree service and gates its joins; without it Smart Connection runs
 * on its own (api_smart_conn.c "tree service port").
 */

#define SC_BSSID_LEN 6
/*
 * TODO (M7): SC_MAX_NODES is used for three different things at once - the
 * neighbour-list cap, the maximum advertised path depth (and therefore the IE
 * size) and the hop ceiling. A 64-entry neighbour list is 64 * sizeof(struct
 * smart_connection_node) of heap in a dense deployment, while the path can
 * never be deeper than the hop limit. Split the three limits.
 */
#define SC_MAX_NODES 64

/* External structure for neighbor info */
typedef struct smart_connection_neighbor_info {
	int8_t current_hop;
	uint8_t bssid[SC_BSSID_LEN];
	int8_t rssi;
	int8_t path_q;	/* the weakest link to the root it advertises: 127 root, -128 none */
} smart_connection_neighbor_info_t;

/* External structure for blacklist info */
typedef struct smart_connection_blacklist_info {
	uint8_t conn_cnt;
	uint8_t bssid[SC_BSSID_LEN];
	uint64_t last_conn_time;
} smart_connection_blacklist_info_t;

typedef enum smart_connection_role {
	SC_ROLE_UNDEFINED = -1,
	SC_ROLE_ROOT,
	SC_ROLE_ROAMER
} smart_connection_role_t;

/* smart_connection_param_t.ap_vif: find the SoftAP vif at start (see there) */
#define SC_AP_VIF_AUTO		(-2)
/* hop max until smart_connection_set_hop_max() (v1.3 had no limit; see there) */
#define SC_HOP_MAX_DEFAULT	8
/* a roam_conn_timeout of 0 (v1.3: wait forever) is taken as this, ms */
#define SC_ROAM_CONN_TIMEOUT_DEFAULT_MS	30000

/* the Rescue Probe action OUI type under vendor_oui when the application
 * leaves smart_connection_param_t.rp_oui_type 0 (the WSIO list: 0x49,
 * WSIO NRC_WSIO_OUI_TYPE_RP) */
#define SC_RP_OUI_TYPE_DEFAULT	0x49

/*
 * The fields of the release SDK's structure first, in its order (an
 * application of that SDK builds unchanged), the ones added since at the end.
 */
typedef struct smart_connection_param {
	int vif;                    	// Station VIF ID (roamer)
	int ip_idx;                 	// v1.3 compatibility, ignored: loop
	                                // detection is the AID path, not the
	                                // IP address, and the IE carries no IP.
	                                // Start no longer needs an IP address.
	smart_connection_role_t role;   // Role of the device (ROOT or ROAMER)
	uint16_t scan_interval;     	// Scan interval (sec)
	uint16_t scan_duration;     	// Scan duration (sec)
	uint32_t roam_conn_timeout;		// Connection timeout (ms) for a roam, the
	                                // no-candidate fallback and the return to
	                                // the previous parent. Size it to the
	                                // security mode: SAE rejoins took ~16 s.
	                                // The distributed auth control's delay
	                                // (the parent's DAC interval) is not
	                                // counted in it: the scans and the key
	                                // exchange only, never the DAC interval.
	                                // 0: SC_ROAM_CONN_TIMEOUT_DEFAULT_MS.
	int8_t sig_margin;          	// Required signal improvement over current (dBm)
	int8_t sig_min;             	// Minimum signal strength to consider (dBm)
	uint32_t vendor_oui;        	// OUI for vendor IE
	uint8_t vendor_subcmd;      	// Subcommand for vendor IE
	char ssid[MAX_SSID_LENGTH + 1]; // Our own SSID. Optional: only used to reject
	                                // neighbors on a different SSID
	                                // (api_smart_conn.c sc_ssid_ok()). Leave
	                                // ssid_len at 0 to keep the previous
	                                // (unfiltered) behavior.
	uint8_t ssid_len;               // Length of ssid, 0 disables the filter
	/* added since the release SDK */
	int ap_vif;                 	// SoftAP VIF the beacon IE is added to,
	                                // -1 for a leaf that never has children.
	                                // The SoftAP does not have to be running
	                                // yet: the IE is added once it is.
	                                // SC_AP_VIF_AUTO, or a vif in STA mode
	                                // (a release SDK application leaves it 0
	                                // - its station vif): the vif in AP mode
	                                // at start, looked up again until one is
	                                // (a roamer only: a root fails to start
	                                // without a vif in AP mode at start).
	uint8_t rp_oui_type;        	// Rescue Probe action: the OUI type under
	                                // vendor_oui (0: SC_RP_OUI_TYPE_DEFAULT;
	                                // WSIO: NRC_WSIO_OUI_TYPE_RP, the same)
} smart_connection_param_t;

/*
 * The five functions of the release API keep the names they shipped with, so
 * that an application written for it builds as it is. Every name added since
 * is smart_connection_...() / smart_connection_..._t / SC_...
 */
nrc_err_t start_smart_connection(smart_connection_param_t *new_param);
nrc_err_t stop_smart_connection(void);
int8_t get_current_hop(void);
int8_t get_neighbor_count(void);
int8_t get_blacklist_count(void);

/* the uplink, smart_connection_status_t.link */
typedef enum smart_connection_link {
	SC_LINK_DETACHED  = 0,	/* no uplink (also: not started, or a root) */
	SC_LINK_CONNECTED = 1,
	SC_LINK_ROAMING   = 2,	/* a roam/fallback connect is under way */
} smart_connection_link_t;

typedef struct smart_connection_status {
	smart_connection_link_t link;
	uint8_t parent[SC_BSSID_LEN];	/* zero while detached */
	int8_t hop;			/* get_current_hop() */
	int8_t path_q;			/* what this node advertises; -128 none, 127 root */
	int8_t rssi;			/* uplink RSSI, -128 while detached */
	uint8_t candidates;		/* advertisers heard in the last listen */
	uint32_t detached_s;		/* for how long, while detached */
} smart_connection_status_t;

/** Snapshot for an application's status report. A root reports hop 0,
 *  path_q 127 and state detached (it has no uplink). */
void smart_connection_get_status(smart_connection_status_t *st);

/** Orphan grace: while the parent advertises hop -1 (lost its own uplink) a
 *  connected node does not roam for this long, then leaves it only for a
 *  candidate at sig_min or better (confirmed, probe-verified) until 2 x the
 *  grace but at least SC_ORPHAN_LAST_RESORT_MIN_MS (60000), then for any
 *  eligible one. Default SC_ORPHAN_GRACE_MS (120000), capped at 3600000;
 *  0 = no hold, the sig_min floor still applies for the minimum. */
void smart_connection_set_orphan_grace_ms(uint32_t ms);
uint32_t smart_connection_get_orphan_grace_ms(void);

/**
 * Link health probe (every trigger off by default - a tree back together
 * from a power loss probed its root, at once with after_join and then on
 * acked_miss / dl_idle_s, and drained the root's TX pool; the acked uplink's
 * dead rule stays; smart_connection_set_link_probe_enable(true) with every
 * trigger off turns acked_miss 2 and dl_idle_s 120 on): the parent's beacons come
 * and the association stands, yet protected unicast between us and the
 * parent is dead - a fast connect restore whose key the hardware does not
 * find, a parent whose unicast to us stopped while its broadcasts and our
 * uplink still go. The probe is a protected round trip to the parent, asked
 * of the service under us (the probe ops it registers; a WSIO build: the
 * tree service's echo), tried 1 + retries times retry_ms apart;
 * none answered is a dead link, told to that service (ops on_dead: the tree
 * service's uplink dead event) and to the dead link callback set inside
 * the SDK, which drop the fast connect record
 * and the link; Smart Connection then joins again. It never drops the link
 * itself. Triggers:
 *  after_join  every association - a join, a roam, a fast connect restore
 *              - once, at the parent's first beacon (our IE) 6 s or more
 *              after Smart Connection first sees it (after a restore's own
 *              probe, unprotected Nulls that only find a parent that
 *              forgot us), waited for up to 3 beacon periods + 1 s; none:
 *              not probed (logged once);
 *  acked_miss  the acked uplink's copies unacked this many in a row (0: off)
 *              while the parent's beacons come; once a row - a parent that
 *              answers leaves the case to the acked uplink's dead rule;
 *  dl_idle_s   the parent's beacons come and no unicast came from it for
 *              this long, s (0: off; at least 10); the probe's reply is one,
 *              so a link with no other unicast is probed once a period.
 * acked_miss and dl_idle_s only while the parent advertises a path (hop >=
 * 0). A second dead link of the same parent within 10 min of a drop is
 * logged, not told (no drop loop).
 * "The parent's beacons come": one with our IE within 3 beacon periods + 1 s.
 * A roamer's, with probe ops registered (else nothing: no way to ask).
 */
typedef struct {
	bool after_join;	/* default false */
	uint8_t acked_miss;	/* default 0 (off) */
	uint16_t dl_idle_s;	/* default 0 (off) */
	uint8_t retries;	/* default 2, at most 5 */
	uint16_t retry_ms;	/* default 2000, 1000..10000 */
} smart_connection_link_probe_cfg_t;

/** In force from the next tick; out-of-range values clamped. NULL: every
 *  trigger off, retries 0 and retry_ms 1000. */
void smart_connection_set_link_probe(const smart_connection_link_probe_cfg_t *c);
void smart_connection_get_link_probe(smart_connection_link_probe_cfg_t *c);
/** The whole probe on / off at run time (default on, with every trigger off:
 *  nothing runs), save: in NVS u8 "sc_lprobe" (0 / 1), read at a roamer's
 *  start. On with every trigger off: acked_miss 2, dl_idle_s 120. */
void smart_connection_set_link_probe_enable(bool on, bool save);
bool smart_connection_get_link_probe_enable(void);
/** Since boot: probes run, of them answered, dead links told. Any may be NULL. */
void smart_connection_get_link_probe_stats(uint32_t *probes, uint32_t *answered, uint32_t *dead);

/** The parent advertises hop -1; *lost_ms (may be NULL) = for how long. */
bool smart_connection_upstream_lost(uint32_t *lost_ms);

/** A roamer's parent heard: *ms (may be NULL) = since its last beacon with
 *  our IE (the link probe's evidence). false: not associated, or none heard
 *  since this association. */
bool smart_connection_parent_beacon_age(uint32_t *ms);

#if defined(WSIO_TEST_CMDS) && WSIO_TEST_CMDS
/** Test builds: root only for ms (0: off) - a node that hears the root at
 *  floor_dbm or better (0: at any level) joins it directly, from a random
 *  point of spread_ms on, and stays there until the mode ends (no roam
 *  away); one that does not keeps its tree. RAM only: a reboot ends it. For a
 *  FOTA of the tree from the root's group frames alone. */
void smart_connection_test_root_only(uint32_t ms, int8_t floor_dbm, uint32_t spread_ms);
/** the mode is on, or it joined the root in this boot */
bool smart_connection_test_root_only_on(void);
#endif

/**
 * The depth of the deepest node, leaves included (R4: a longer path is a
 * loop still growing). 0..SC_MAX_NODES; SC_HOP_MAX_DEFAULT until set. Every
 * node of a tree needs the same value. The R2 hold after a path change is
 * hop_max x (IE interval + beacon period), so do not set it far above the
 * real depth. v1.3's Smart Connection had no limit; a v1.3 application that
 * never calls this gets SC_HOP_MAX_DEFAULT.
 * @return 0, or (uint8_t)-1 if max_hop is out of range
 */
uint8_t smart_connection_set_hop_max(uint8_t max_hop);

/**
 * Advertise only, before start_smart_connection(): put hop -1 - with the root
 * and path saved in NVS, if any - on the beacon of p->ap_vif, a SoftAP the
 * boot restored (fast connect) while its uplink was not. Its children then see
 * their parent orphaned instead of the hop they heard before the reboot. No
 * task, no scan; start_smart_connection() takes the IE over in place.
 * @param p  the parameters start_smart_connection() will get (roamer, ap_vif)
 * @return NRC_FAIL on bad args, while running, or if hostapd refused the IE
 */
nrc_err_t smart_connection_advertise_orphan(const smart_connection_param_t *p);

/**
 * Weak-link recovery: after this many scan cycles in a row with the parent's
 * RSSI under sig_min - the dead-band, a connected node roams (confirmed, probe-verified) to
 * the best candidate at sig_min or better - lowest hop, then path_q, R1..R5
 * and hop_max passed, its path's weakest link above the current one - even
 * at a higher hop. Default SC_WEAK_LINK_CYCLES (3), capped at 20; 0 = off.
 */
void smart_connection_set_weak_link_cycles(uint8_t cycles);
/** The setting; *streak / *rssi (may be NULL): the current run of weak
 *  cycles and the parent's RSSI in its last one. */
uint8_t smart_connection_get_weak_link_cycles(uint8_t *streak, int8_t *rssi);

/**
 * The roam thresholds at run time: sig_min (dBm, the floor a candidate must
 * reach and under which the parent counts as weak; clamped to -100..-1) and
 * sig_margin (dB, how much an improvement candidate must beat the parent by;
 * capped at 50). In force from the next scan cycle on - the cycle under way
 * keeps its values. start_smart_connection() resets both to its parameters,
 * so set them after it.
 */
void smart_connection_set_sig_min(int8_t dbm);
int8_t smart_connection_get_sig_min(void);
void smart_connection_set_sig_margin(uint8_t db);
uint8_t smart_connection_get_sig_margin(void);

/**
 * The dead-band around sig_min (dB): while its own path is healthy (q at
 * sig_min or better) a connected node takes a candidate path by score only
 * at sig_min + db or better, and its parent counts towards the weak-link
 * roam only under sig_min - db; between the two it keeps the parent it has.
 * db < 0: the default - the score's hyst (sig_margin / 2, at least 4) with
 * the path score (smart_connection_set_parent_select()), 0 otherwise; capped
 * at 20. In force from the next scan cycle;
 * start_smart_connection() leaves it. The getter returns the value in force,
 * *dflt (may be NULL) true when that is the default.
 */
void smart_connection_set_sig_deadband(int8_t db);
uint8_t smart_connection_get_sig_deadband(bool *dflt);

/**
 * The AID path this node holds right now: its parent's path plus its own AID,
 * root's child first - the path its beacon advertises, on a leaf too.
 * @param buf  out, the path; SC_MAX_NODES bytes always hold it
 * @param len  in: capacity of buf; out: path length (0 on the root)
 * @return false while there is none (not started, not attached, AID or
 *         parent IE not known yet) or it does not fit in buf; *len is 0 then
 */
bool smart_connection_get_path(uint8_t *buf, uint8_t *len);

/** The root's MAC as the parent's beacon IE names it (the root: its own
 *  SoftAP MAC); false while not started or not known. Not authenticated. */
bool smart_connection_get_root(uint8_t root[SC_BSSID_LEN]);

/**
 * @brief Get the stored neighbor list (snapshot from last scan)
 * @param list Output array to store neighbor info
 * @param max_count Maximum number of entries to copy
 * @return Number of entries copied
 */
int smart_connection_get_neighbor_list(smart_connection_neighbor_info_t *list, int max_count);

/*
 * Path score (api_smart_conn.c; on with SC_PARENT_SELECT_SCORE): a connected
 * node whose parent advertises a path_q picks its parent by
 *     q     = min(link RSSI, path_q)      the weakest link to the root
 *     score = min(q, sig_min) - hop_cost x hop
 * and moves when a candidate's score reaches its parent's + hyst.
 * hyst = max(sig_margin / 2, 4), hop_cost = hyst + tol, tol = 3 dB: a path
 * one hop shorter wins while at most tol weaker.
 */

/*
 * How a connected node picks its parent:
 *  SC_PARENT_SELECT_TIERS  the 3-tier selection (hop, then RSSI; rule 3: no
 *                          candidate whose path_q is under -80 dBm) - the
 *                          default
 *  SC_PARENT_SELECT_SCORE  the path score above while connected through a
 *                          parent that advertises a path_q (the tiers decide
 *                          what it cannot judge, without rule 3); a join that
 *                          keeps failing to the same target doubles its skip
 *                          (3 .. 128 scan cycles); the sig_min dead-band
 *                          defaults to the score's hyst. The WSIO samples
 *                          set it.
 * Kept until a reset; start_smart_connection() leaves it. In force from the
 * next scan cycle.
 */
typedef enum {
	SC_PARENT_SELECT_TIERS = 0,
	SC_PARENT_SELECT_SCORE = 1,
} smart_connection_parent_select_t;

void smart_connection_set_parent_select(smart_connection_parent_select_t mode);
smart_connection_parent_select_t smart_connection_get_parent_select(void);
typedef struct smart_connection_score_info {
	bool valid;		/* a decision by score was made since start */
	bool latest;		/* it was the last selection's (false: the tiers
				 * decided that one, this is an older decision) */
	uint32_t age_ms;	/* since it was made */
	int8_t sig_min;		/* what it scored with */
	int8_t hyst;
	int8_t hop_cost;
	int8_t tol;
	uint8_t parent[SC_BSSID_LEN];
	int16_t cur_score;	/* through the parent */
	int8_t cur_q;
	uint8_t cur_hop;	/* our hop through it */
	bool have_best;		/* a candidate qualified */
	uint8_t best_bssid[SC_BSSID_LEN];
	int16_t best_score;
	int8_t best_q;
	uint8_t best_hop;
	bool move;		/* best_score >= cur_score + hyst: a roam, still
				 * subject to dwell, confirm and probe verify */
} smart_connection_score_info_t;

/** The last parent decision made by path score; false while there is none. */
bool smart_connection_get_score_info(smart_connection_score_info_t *info);
/** hyst, hop_cost and tol as the next selection uses them (any may be NULL). */
void smart_connection_get_score_params(int8_t *hyst, int8_t *hop_cost, int8_t *tol);
/** The score of a path through a neighbor heard at link_rssi that advertises
 *  nb_hop and path_q (-128: none, 127: the root), with the current sig_min. */
int16_t smart_connection_path_score(int8_t link_rssi, int8_t path_q, int8_t nb_hop);
/*
 * Smart Connection's cycle listens to beacons, connected or not. A detached
 * node that hears nobody sends a Rescue Probe and probes once per
 * detachment; a tree lost probes every channel (after the tree-lost
 * time). The application's
 * first join is its own (nrc_wifi_scan_discover()).
 *
 * smart_connection_set_dyn_policy(): the values the dynamic relay's
 * switches take while they follow (the default; every switch can be set
 * explicitly instead, below): the fields in set (SC_DYN_POL_*) take the
 * application's values, the others keep what an earlier call set (off
 * until one does); NULL: all off. Nothing comes
 * from the root: every node's own settings (NVS sc_rp / sc_bp, "sc rp|bp")
 * and its application's values. WSIO: the samples hand
 * over bp of their discovery setting (active_dyn). rp: the Rescue
 * Probe; bp: the relay beacon off allowed. Plain values, as often as the
 * caller likes; nothing set: no state. Builds without the dynamic relay
 * (INCLUDE_SC_DYN): nothing.
 */
#define SC_DYN_POL_RP		0x02
#define SC_DYN_POL_BP		0x04
typedef struct {
	bool rp;
	bool bp;
	uint8_t set;		/* SC_DYN_POL_*: the fields this call sets */
} smart_connection_dyn_policy_t;
void smart_connection_set_dyn_policy(const smart_connection_dyn_policy_t *p);

void smart_connection_relay_restore(int ap_vif);

/*
 * Bench knob: a fixed RSSI or an RSSI offset per BSSID (RAM only, up to
 * SC_RSSI_CTL_MAX BSSIDs, none by default). The neighbor list keeps the
 * measured average; the parent selection (tiers and path score), the
 * weak-link roam, the parent's own RSSI and the path_q this node advertises
 * use the value with these applied. A fixed RSSI ignores the offset.
 */
#define SC_RSSI_CTL_MAX		8
#define SC_RSSI_F_OFFSET	0x01
#define SC_RSSI_F_FIXED		0x02

typedef struct smart_connection_rssi_ctl {
	uint8_t bssid[SC_BSSID_LEN];
	uint8_t flags;		/* SC_RSSI_F_*, 0: slot free */
	int8_t offset;		/* dB, added to the measured RSSI */
	int8_t fixed;		/* dBm, replaces it */
} smart_connection_rssi_ctl_t;

/** @return 0, -1 on a NULL bssid, a full table or no memory for the table */
int smart_connection_set_rssi_fixed(const uint8_t *bssid, int8_t dbm);
int smart_connection_set_rssi_offset(const uint8_t *bssid, int8_t db);
/** Both of bssid, of every BSSID if NULL. @return the entries removed */
int smart_connection_clear_rssi(const uint8_t *bssid);
int smart_connection_get_rssi_ctl(smart_connection_rssi_ctl_t *list, int max_count);
/** measured with the knob of bssid applied */
int8_t smart_connection_rssi_applied(const uint8_t *bssid, int8_t measured);

/**
 * @brief Get the current blacklist. This Smart Connection keeps none:
 *        nothing is copied and 0 is returned (get_blacklist_count() is 0 too).
 * @param list Output array to store blacklist info
 * @param max_count Maximum number of entries to copy
 * @return Number of entries copied
 */
int smart_connection_get_blacklist(smart_connection_blacklist_info_t *list, int max_count);

/* a start_smart_connection() took its parameters (the settings below a
 * start would overwrite are in force from then) */
bool smart_connection_is_started(void);

/*
 * The tree-lost round before its time: after n detached joins in a row
 * whose target the scan on a pin (one channel, or two with a channel
 * switch hint) did not find, Smart Connection searches every channel
 * without waiting for the tree-lost time.
 * 0: off. Default: 3 in a build with Smart Connection's extensions
 * (make CONFIG_SMART_CONN = 2, with or without WSIO).
 * From the next failed join on.
 */
void smart_connection_set_pin_fail_round(uint8_t n);
uint8_t smart_connection_get_pin_fail_round(void);


/*
 * ---- The uplink from the first join on (added since v1.3) -----------------
 *
 * smart_connection_set_network() before start_smart_connection() gives
 * Smart Connection the first join as well as every rejoin. A roamer whose
 * STA is associated at the start (the boot's fast connect restore, or the
 * application's own join, as the release SDK's applications do) is not
 * joined again: the link's channel becomes the network's for this boot
 * (its scan list goes on the vif at the first loss). One that is not is
 * joined by the scan task before its first cycle: per SSID of the list a
 * discovery scan by probe (nrc_wifi_scan_discover(); the active-scan
 * spread's start jitter, nrc_wifi_scan_set_spread() d_boot_s, is the
 * UMAC's), the strongest BSS heard (the pinned BSSID only, when the network
 * names one) joined pinned to its BSSID and channel at the roam dwell; none
 * heard or the join failed - again after 5 s doubling to 30 s, each
 * x U(0.5, 1.5), until it holds or stop_smart_connection(). A scan list of
 * more than one channel (or none: every channel) is the discoveries'; each
 * join is pinned to the channel its BSS was heard on (at the BSS's width),
 * and once joined that channel stays the scan list - the rejoins and roams
 * scan the tree's channel, a tree-lost round every one. A restored link
 * already lost at the start: the supplicant's reconnect scan is aborted,
 * the first join's goes instead. No network set (NULL): the release SDK's
 * start - the application joins.
 *
 * The network is copied; its strings and its scan list are the
 * application's (its Wi-Fi config's), kept by reference: they have to
 * outlive the service. Credentials stay the application's - in its config
 * and NVS. NRC_FAIL: the service running (set it before the start).
 */
#define SC_NET_SSID_MAX		4

/* one join, as Smart Connection picked it (smart_connection_network_t join) */
typedef struct smart_connection_join {
	const char *ssid;		/* the SSID the BSS was heard with */
	const char *bssid;		/* "xx:xx:xx:xx:xx:xx" */
	uint16_t freq;			/* its channel, the scan result's (WIFI_CONFIG channel) */
	uint8_t bw;			/* the network's bandwidth (the link's after a switch; a list of
					 * more than one channel: the BSS's); 0: none */
	bool active;			/* the spread on: the join's scans active (WIFI_CONFIG scan_mode) */
	uint32_t timeout_ms;		/* the join's (WIFI_CONFIG conn_timeout) */
} smart_connection_join_t;

typedef struct smart_connection_network {
	/* the SSIDs a node joins (the root's, relays' of their own); the first
	 * NULL or "" ends the list. None (ssid[0] NULL): any SSID whose BSS
	 * carries our IE (the vendor OUI / subcommand of the start) */
	const char *ssid[SC_NET_SSID_MAX];
	uint8_t security;		/* WIFI_SEC_* (WIFI_CONFIG security_mode) */
	const char *password;		/* WIFI_CONFIG password; NULL: none */
	const uint16_t *scan_freq;	/* WIFI_CONFIG scan_freq_list; NULL / 0: every channel */
	uint8_t scan_freq_num;
	uint8_t bw;			/* WIFI_CONFIG bw (0: the channels' own) */
	const char *bssid;		/* pinned (WIFI_CONFIG bssid); NULL, "", "any", 00:..:00: none */
	uint32_t conn_timeout_ms;	/* a join; 0: the start's roam_conn_timeout */
	/* The join itself, after the pin: NULL - Smart Connection's (the SSID,
	 * the BSSID, the channel, the security and password on the vif, fast
	 * connect armed, nrc_wifi_connect_ex()). An application whose vif needs
	 * more of its Wi-Fi config (EAP, PMK, SAE groups / PWE, auth control,
	 * listen interval, ...) joins here with it - wifi_connect_common.c's
	 * wifi_connect_with_vif() with j's BSSID, channel, timeout and scan mode.
	 * Smart Connection's scan task. */
	tWIFI_STATUS (*join)(void *ctx, int vif, const smart_connection_join_t *j);
	void *join_ctx;
} smart_connection_network_t;

nrc_err_t smart_connection_set_network(const smart_connection_network_t *net);

/*
 * The first join over a one-channel scan list (added since v1.3): after n
 * discoveries in a row that heard no BSS of the network - or the tree-lost
 * time after the first one - the list
 * is every channel for the rest of the first join, which then pins the
 * channel it joins, as a list of more than one channel does. A node whose
 * fast connect record names a channel the tree has left finds it so. 0 (the
 * default): never, the list stays the application's. Before the start.
 */
void smart_connection_set_first_join_widen(uint8_t n);

/*
 * The find pass of a search over many channels (added since v1.3): the first
 * join over a list of more than one channel (or every one) and a tree-lost
 * round first scan the list actively at this dwell (ms), one probe a channel
 * without the spread, and run their discovery only on the channels a BSS of
 * the tree answered on (at most 4). 0: no find pass, the discovery over
 * every channel. Below 20: 20. Default: the build's SC_FIND_DWELL_MS (100,
 * the vendor's active scan dwell). NVS: SC_NVS_FIND_DWELL
 * (smart_connection_tuning_*_find_dwell()), the application's to load.
 */
void smart_connection_set_find_dwell(uint16_t ms);
uint16_t smart_connection_get_find_dwell(void);

/*
 * A relay's SoftAP, started and moved by Smart Connection (a roamer with an
 * AP vif): start() once the uplink is up, on the uplink's channel and
 * bandwidth (again every second while it fails - return NRC_FAIL, also for
 * "not yet": the application's own layer not up); after a join on another
 * channel move() (NULL: stop() then start()), unless the SoftAP is there
 * already (a roam channel switch or a tree-lost round took it along); a
 * channel switch of the parent the uplink followed moves it with the radio
 * - no call. start() may find the SoftAP running (fast connect restored it,
 * a start before a stop of the service): kept as it is, or restarted - the
 * application's. The SoftAP's configuration (SSID, beacon interval, ...) is
 * the application's, in the ops. Smart Connection's scan task. NULL: none
 * (the release SDK's - the application runs its SoftAP). May be set before
 * or after the start; the ops are kept by reference.
 */
typedef struct smart_connection_softap_ops {
	nrc_err_t (*start)(void *ctx, uint16_t freq, uint8_t bw);
	nrc_err_t (*stop)(void *ctx);
	nrc_err_t (*move)(void *ctx, uint16_t freq, uint8_t bw);
} smart_connection_softap_ops_t;

void smart_connection_set_softap_ops(const smart_connection_softap_ops_t *ops, void *ctx);

/*
 * Smart Connection's tuning in NVS (the keys a WSIO node saved them under,
 * kept): the roam thresholds, the sig_min dead-band, the discovery mode
 * and its jitter. *_set_*(): applied where Smart Connection applies them
 * and saved; the discovery and its jitter are read by the application
 * (smart_connection_tuning_disc_get(), which returns the new values at
 * once). The
 * start_smart_connection() parameters are not read from NVS by the
 * service: smart_connection_tuning_sig_load() for the application's.
 */
#define SC_NVS_SIG_MIN		"sc_sig_min"	/* int8, dBm */
#define SC_NVS_SIG_MARGIN	"sc_sig_margin"	/* int8, dB */
#define SC_NVS_DEADBAND		"sc_dead"	/* int8, dB */
#define SC_NVS_FIND_DWELL	"sc_find_dw"	/* u16 ms: smart_connection_set_find_dwell() */
#define SC_NVS_DISC		"wsio_disc"	/* u8: 0..SC_TUNING_DISC_MAX (NRC_WSIO_TREE_DISC_*) */
#define SC_NVS_DBOOT		"wsio_dboot"	/* u16, s */
#define SC_NVS_DREJOIN		"wsio_drejoin"	/* u16, s */
#define SC_TUNING_SIG_MIN_DEFAULT	(-70)
/*
 * The sig_min a setting may take (smart_connection_tuning_set_sig_min(), its
 * console "scsigmin" and a WSIO node's CTRL SIGMIN, the tree setting
 * sig_min): one range for every path. sig_min is two lines a dead-band db
 * (default sig_margin / 2 = 5 dB) apart on either side: a healthy node takes
 * a candidate path only at sig_min + db, and its parent counts as weak only
 * under sig_min - db. At -95 the weak line is -100 dBm, the receiver's floor:
 * lower and the weak-link roam never fires. At -50 a candidate needs -45 dBm:
 * higher and nearly every real link is weak, the node roams for ever - a
 * typo like -30 is refused. A candidate's link still has to reach -80 dBm
 * (SC_LINK_FLOOR) to be joined by score: under -75 sig_min only moves the
 * weak line. smart_connection_set_sig_min() itself still takes -100..-1.
 */
#define SC_TUNING_SIG_MIN_LO		(-95)
#define SC_TUNING_SIG_MIN_HI		(-50)
#define SC_TUNING_DEADBAND_MAX		20
#define SC_TUNING_DISC_PASSIVE		1
#define SC_TUNING_DISC_MAX		3

/* the saved sig_min (SC_TUNING_SIG_MIN_LO..HI) / sig_margin (0..50) over
 * *sig_min / *sig_margin (either NULL: not read); out-of-range values left */
void smart_connection_tuning_sig_load(int8_t *sig_min, int8_t *sig_margin);
/* a roam threshold (SC_NVS_SIG_MIN / SC_NVS_SIG_MARGIN) saved for the next start */
bool smart_connection_tuning_sig_save(const char *key, int8_t v);
/* sig_min now and saved, clamped to SC_TUNING_SIG_MIN_LO..HI; 0:
 * SC_TUNING_SIG_MIN_DEFAULT now, the key deleted. SC_NVS_SIG_MIN is the one
 * saved sig_min: the WSIO tree setting sig_min is kept there too, so the
 * last of "scsigmin", CTRL SIGMIN and "wsio cfg sig_min" is what the next
 * start takes. */
bool smart_connection_tuning_set_sig_min(int8_t dbm);
/* the saved sig_min; 0: none */
int8_t smart_connection_tuning_sig_min_saved(void);
/* the dead-band now and saved (0..SC_TUNING_DEADBAND_MAX); -1: the default, the key deleted */
bool smart_connection_tuning_set_deadband(int8_t db);
/* the saved dead-band; -1: none */
int8_t smart_connection_tuning_deadband_saved(void);
/* the find pass dwell now and saved (ms, 0: off); -1: the build's, the key
 * deleted */
bool smart_connection_tuning_set_find_dwell(int32_t ms);
/* the saved one; -1: none */
int32_t smart_connection_tuning_find_dwell_saved(void);
/* the discovery: the defaults given, NVS over them (out of range: passive /
 * NRC_SCAN_SPREAD_D_*_MAX_S); once at the application's start */
void smart_connection_tuning_disc_load(uint8_t mode, uint16_t d_boot_s, uint16_t d_rejoin_s);
bool smart_connection_tuning_set_disc(uint8_t mode);
bool smart_connection_tuning_set_jitter(uint16_t d_boot_s, uint16_t d_rejoin_s);
void smart_connection_tuning_disc_get(uint8_t *mode, uint16_t *d_boot_s, uint16_t *d_rejoin_s);

#endif /* INCLUDE_SMART_CONN */
#endif /* __WIFI_SMART_CONNECTION__ */
