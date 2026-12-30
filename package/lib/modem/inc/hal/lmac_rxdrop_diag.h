#ifndef LMAC_RXDROP_DIAG_H
#define LMAC_RXDROP_DIAG_H

/*
 * NRC diag [APDIAG]: the RX frames the LMAC drops with no
 * log line, per transmitter. The root evicted associated stations whose
 * uplink never reached the driver for 5 min (BSS max idle) while they kept
 * receiving its beacons; a station with a key that is not the root's is
 * ACKed by the HW and then lost in the LMAC as a MIC error.
 *
 * Kinds: mic (error_mic), key (error_key: no key found; rxh_check_error
 * passes it on and the driver's replay gate drops it), notok (!okay with
 * neither a CRC nor a match error: length / other). CRC and match errors
 * carry no usable TA (and a 200-node tree overhears many): totals only,
 * with the descriptor ring's other counts, kept here in uint32_t
 * (DESC_RING.m_stats is uint8_t and stays, for the core dump).
 *
 * Up to RXDROP_DIAG_TA_N transmitters; a new one takes the entry with the
 * fewest drops (evicted counts them). The counting (lmac_downlink.c) runs
 * from RAM with the RX path; the reports (lmac_rxdrop_diag.c) from flash.
 */
#define RXDROP_DIAG_TA_N	32
enum { RXDROP_DIAG_MIC, RXDROP_DIAG_KEY, RXDROP_DIAG_NOTOK, RXDROP_DIAG_KINDS };

struct rxdrop_diag_ta {
	uint8_t ta[6];
	uint32_t n[RXDROP_DIAG_KINDS];
};

struct rxdrop_diag {
	struct rxdrop_diag_ta ta[RXDROP_DIAG_TA_N];
	uint32_t sum[RXDROP_DIAG_KINDS];
	uint32_t evicted;
	uint8_t last[RXDROP_DIAG_KINDS][6];	/* TA of the last drop of each kind */
	uint32_t dl[MAX_DL_STATS];		/* DESC_RING.m_stats in uint32_t */
};

extern struct rxdrop_diag g_rxdrop_diag;

#endif /* LMAC_RXDROP_DIAG_H */
