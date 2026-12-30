/*
 * DPP over TCP — stubs for a build without an IP stack.
 *
 * DPP itself runs over 802.11 action frames and keeps working; only the TCP
 * transport (Controller/Relay) needs sockets. Rather than compiling that
 * transport out at every call site, this file answers "not available" so the
 * rest of DPP builds and links unchanged.
 */

#include "utils/includes.h"
#include "utils/common.h"
#include "dpp.h"

#if defined(CONFIG_DPP) && !defined(SUPPORT_LWIP)

int dpp_relay_add_controller(struct dpp_global *dpp,
			     struct dpp_relay_config *config)
{
	return -1;
}

void dpp_relay_remove_controller(struct dpp_global *dpp,
				 const struct hostapd_ip_addr *addr)
{
}

int dpp_relay_listen(struct dpp_global *dpp, int port,
		     struct dpp_relay_config *config)
{
	return -1;
}

void dpp_relay_stop_listen(struct dpp_global *dpp)
{
}

int dpp_relay_rx_action(struct dpp_global *dpp, const u8 *src, const u8 *hdr,
			const u8 *buf, size_t len, unsigned int freq,
			const u8 *i_bootstrap, const u8 *r_bootstrap,
			void *cb_ctx)
{
	return -1;
}

int dpp_relay_rx_gas_req(struct dpp_global *dpp, const u8 *src, const u8 *data,
			 size_t data_len)
{
	return -1;
}

bool dpp_relay_controller_available(struct dpp_global *dpp)
{
	return false;
}

void dpp_relay_flush_controllers(struct dpp_global *dpp)
{
}

int dpp_controller_start(struct dpp_global *dpp,
			 struct dpp_controller_config *config)
{
	return -1;
}

int dpp_controller_set_params(struct dpp_global *dpp,
			      const char *configurator_params)
{
	return -1;
}

void dpp_controller_stop(struct dpp_global *dpp)
{
}

void dpp_controller_stop_for_ctx(struct dpp_global *dpp, void *cb_ctx)
{
}

struct dpp_authentication * dpp_controller_get_auth(struct dpp_global *dpp,
						    unsigned int id)
{
	return NULL;
}

void dpp_controller_new_qr_code(struct dpp_global *dpp,
				struct dpp_bootstrap_info *bi)
{
}

void dpp_controller_pkex_add(struct dpp_global *dpp,
			     struct dpp_bootstrap_info *bi,
			     const char *code, const char *identifier)
{
}

bool dpp_controller_is_own_pkex_req(struct dpp_global *dpp,
				    const u8 *buf, size_t len)
{
	return false;
}

int dpp_tcp_pkex_init(struct dpp_global *dpp, struct dpp_pkex *pkex,
		      const struct hostapd_ip_addr *addr, int port,
		      void *msg_ctx, void *cb_ctx,
		      int (*pkex_done)(void *ctx, void *conn,
				       struct dpp_bootstrap_info *bi))
{
	return -1;
}

int dpp_tcp_init(struct dpp_global *dpp, struct dpp_authentication *auth,
		 const struct hostapd_ip_addr *addr, int port,
		 const char *name, enum dpp_netrole netrole,
		 const char *mud_url,
		 const char *extra_conf_req_name,
		 const char *extra_conf_req_value,
		 void *msg_ctx, void *cb_ctx,
		 int (*process_conf_obj)(void *ctx,
					 struct dpp_authentication *auth),
		 bool (*tcp_msg_sent)(void *ctx,
				      struct dpp_authentication *auth))
{
	return -1;
}

void dpp_tcp_init_flush(struct dpp_global *dpp)
{
}

int dpp_tcp_auth(struct dpp_global *dpp, void *_conn,
		 struct dpp_authentication *auth, const char *name,
		 enum dpp_netrole netrole, const char *mud_url,
		 const char *extra_conf_req_name,
		 const char *extra_conf_req_value,
		 int (*process_conf_obj)(void *ctx,
					 struct dpp_authentication *auth),
		 bool (*tcp_msg_sent)(void *ctx,
				      struct dpp_authentication *auth))
{
	return -1;
}

bool dpp_tcp_conn_status_requested(struct dpp_global *dpp)
{
	return false;
}

void dpp_tcp_send_conn_status(struct dpp_global *dpp,
			      enum dpp_status_error result,
			      const u8 *ssid, size_t ssid_len,
			      const char *channel_list)
{
}

#endif /* CONFIG_DPP && !SUPPORT_LWIP */
