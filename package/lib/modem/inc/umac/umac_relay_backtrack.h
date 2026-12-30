#ifndef UMAC_RELAY_BACKTRACK_H
#define UMAC_RELAY_BACKTRACK_H

#include "system_common.h"

#if defined(INCLUDE_STANDALONE) && defined(INCLUDE_STA_CSA_SUPPORT)

/**
 * @brief Enable or disable relay backtrack feature.
 *        When enabled, if a relay reconnects to its parent AP on a different channel,
 *        it will temporarily switch back to the old channel and transmit CSA beacons
 *        to notify downstream STAs/relays of the channel change.
 *
 * @param enable  true to enable, false to disable
 */
void umac_relay_backtrack_set_enable(bool enable);

/**
 * @brief Check if relay backtrack feature is enabled
 * @return true if enabled
 */
bool umac_relay_backtrack_get_enable(void);

/**
 * @brief Set the number of CSA beacons to transmit on the old channel
 *        before switching back to the new channel.
 *
 * @param count  Number of CSA beacons (1~20, default: 5)
 */
void umac_relay_backtrack_set_beacon_count(uint8_t count);

/**
 * @brief Get the configured CSA beacon count
 * @return CSA beacon count
 */
uint8_t umac_relay_backtrack_get_beacon_count(void);

/**
 * @brief Called when relay STA disconnects due to beacon loss.
 *        Saves the current operating frequency as the old channel
 *        for potential backtrack later.
 *
 * @param sta_vif_id  STA interface vif_id that disconnected
 */
void umac_relay_backtrack_save_old_channel(int8_t sta_vif_id);

/**
 * @brief Called when relay STA reconnects to parent AP.
 *        Compares saved old channel with current channel and triggers
 *        backtrack if channel changed and downstream STAs exist.
 *
 * @param sta_vif_id  STA interface vif_id that reconnected
 */
void umac_relay_backtrack_on_reconnect(int8_t sta_vif_id);

/**
 * @brief Called from LME_CSA handler when relay AP's CSA count reaches 0.
 *        Switches channel back to the new (parent) channel.
 */
void umac_relay_backtrack_complete(void);

/**
 * @brief Check if relay backtrack is currently in progress
 * @return true if backtrack is active
 */
bool umac_relay_backtrack_is_active(void);

#else /* !INCLUDE_STANDALONE || !INCLUDE_STA_CSA_SUPPORT */

static inline void umac_relay_backtrack_set_enable(bool enable) {}
static inline bool umac_relay_backtrack_get_enable(void) { return false; }
static inline void umac_relay_backtrack_set_beacon_count(uint8_t count) {}
static inline uint8_t umac_relay_backtrack_get_beacon_count(void) { return 0; }
static inline void umac_relay_backtrack_save_old_channel(int8_t sta_vif_id) {}
static inline void umac_relay_backtrack_on_reconnect(int8_t sta_vif_id) {}
static inline void umac_relay_backtrack_complete(void) {}
static inline bool umac_relay_backtrack_is_active(void) { return false; }

#endif /* INCLUDE_STANDALONE && INCLUDE_STA_CSA_SUPPORT */

#endif /* UMAC_RELAY_BACKTRACK_H */
