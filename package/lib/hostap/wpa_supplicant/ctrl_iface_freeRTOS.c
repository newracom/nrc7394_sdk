#include "utils/includes.h"
#include "utils/common.h"
#include "config.h"
#include "wpa_supplicant_i.h"
#include "ctrl_iface.h"
#include "ctrl_iface_freeRTOS.h"
#include "system_common.h"
#include "driver_nrc.h"
#include "eloop_freeRTOS.h"
#include "system_modem_api.h"


#ifdef CONFIG_NO_STDOUT_DEBUG
#ifdef wpa_printf
#undef wpa_printf
extern int wpa_debug_level;
static void wpa_printf(int level, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	system_vprintf(fmt, ap);
	system_printf("\n");
	va_end(ap);
}
#endif
#endif

/***********************************************************************************************************/

struct ctrl_iface_priv {
	struct wpa_supplicant *wpa_s;
};

struct ctrl_iface_global_priv {
	struct ctrl_iface_priv 	*ctrl_if[NRC_WPA_NUM_INTERFACES];
};

static struct ctrl_iface_global_priv* global_ctrl_if = NULL;


static struct wpa_supplicant *wpa_get_wpa_from_vif(int vif_id)
{

	if (vif_id < 0 || vif_id >= NRC_WPA_NUM_INTERFACES ||
	    !global_ctrl_if || !global_ctrl_if->ctrl_if[vif_id]) {
		return NULL;
	}
	return global_ctrl_if->ctrl_if[vif_id]->wpa_s;
}

/***********************************************************************************************************/

static SemaphoreHandle_t g_ctrl_if_lock = NULL;

static int _ctrl_iface_lock_init (void)
{
	if (!g_ctrl_if_lock) {
		g_ctrl_if_lock = xSemaphoreCreateMutex();
		if (!g_ctrl_if_lock) {
			wpa_printf(MSG_ERROR, "WPA: %s() failed\n", __func__);
			return -1;
		}
	}

	return 0;
}

static void _ctrl_iface_lock_deinit (void)
{
	if (g_ctrl_if_lock) {
		vSemaphoreDelete(g_ctrl_if_lock);
		g_ctrl_if_lock = NULL;
	}
}

static bool _ctrl_iface_lock (void)
{
	const int timeout_msec = 60 * 1000;

	if (!g_ctrl_if_lock) {
		wpa_printf(MSG_ERROR, "WPA: %s(), null\n", __func__);
		return false;
	}

	if (!xSemaphoreTake(g_ctrl_if_lock, pdMS_TO_TICKS(timeout_msec)))	{
		wpa_printf(MSG_ERROR, "WPA: %s(), timeout, %d-msec\n", __func__, timeout_msec);
		return false;
	}

	return true;
}

static bool _ctrl_iface_unlock (void)
{
	if (!g_ctrl_if_lock) {
		wpa_printf(MSG_ERROR, "WPA: %s(), null\n", __func__);
		return false;
	}

	if (!xSemaphoreGive(g_ctrl_if_lock)) {
		wpa_printf(MSG_ERROR, "WPA: %s(), no space\n", __func__);
		return false;
	}

	return true;
}

/***********************************************************************************************************/

int ctrl_iface_receive(int vif_id, char *cmd)
{
	struct wpa_supplicant *wpa_s = wpa_get_wpa_from_vif(vif_id);
	int ret = -1;

	if (wpa_s) {
		char *reply;
		size_t reply_len;
		int i;

		for (i = 0 ; cmd[i] != ' ' && cmd[i] != '\0' ; i++)
			cmd[i] = toupper(cmd[i]);

		reply = wpa_supplicant_ctrl_iface_process(wpa_s, cmd, &reply_len);

		if (!reply || reply_len <= 0)
			wpa_printf(MSG_DEBUG, "WPA: Control interface response 'INVALID'");
		else {
			if (reply[reply_len - 1] == '\n')
				reply[--reply_len] = '\0'; /* remove new line */
			else
				reply[reply_len] = '\0';

			if (strcmp(reply, "OK") == 0 || (strcmp(reply, "FAIL") != 0 && strcmp(reply, "UNKNOWN COMMAND") != 0))
				ret = 0;

			if (reply_len <= 30)
				wpa_printf(MSG_DEBUG, "WPA: Control interface response '%s' (%d)", reply, reply_len);
			else {
				wpa_printf(MSG_DEBUG, "WPA: Control interface response (%d)", reply_len);
				for (i = 0; i < reply_len; i += PRINT_BUFFER_SIZE)
					wpa_printf(MSG_INFO, "%.*s", PRINT_BUFFER_SIZE, reply + i);
			}
		}

		if (reply)
			os_free(reply);
	}

	return ret;
}

int wpa_cmd_receive(int vif_id, int argc, char *argv[])
{
	int i = 0;

	if (argc <= 1)
	{
		return -1;
	}

	/* wpa_supplicant not started yet (early boot): its queue does not exist. */
	if (eloop_message_queue_req == NULL)
	{
		return -3;
	}

	eloop_msg_t eloop_msg;
	char *buf = os_zalloc(ELOOP_MESSAGE_BUF_SIZE);

	if (buf == NULL)
	{
		return -2;
	}

	eloop_msg.vif_id = vif_id;
	eloop_msg.wait_rsp = 0;
	eloop_msg.buf = buf;
	sprintf(buf, "%s", argv[1]);

	//If there are additional strings separated by spaces,
	//input them starting from 2.
	for (i = 2; i < argc; i++) {
		sprintf(buf + strlen(buf), " %s", argv[i]);
	}
	if (xQueueSend(eloop_message_queue_req, &eloop_msg, 0) != pdPASS) {
		os_free(buf);
		return -3;
	}
	eloop_run_signal();

	return 0;
}

/***********************************************************************************************************/

ctrl_iface_resp_t *ctrl_iface_receive_response(int vif_id, const char *fmt, ...)
{
	struct wpa_supplicant *wpa_s = wpa_get_wpa_from_vif(vif_id);
	ctrl_iface_resp_t *resp = NULL;

	if (wpa_s)
	{
		char *cmd = NULL;
		int cmd_len = 0;
		va_list ap, ap_copy;

		va_start(ap, fmt);

		va_copy(ap_copy, ap);
		cmd_len = os_strlen(fmt) + os_strlen(va_arg(ap_copy, char*)); /* for certificate length(256 and above) */
		if (cmd_len < 256)
			cmd_len = 256;
		va_end(ap_copy);

		/* NRC: out of heap (a join storm on a many-station SoftAP) is
		 * no reason to stop: NULL, the caller's "no reply" */
		cmd = os_malloc(cmd_len + 1);
		if (!cmd) {
			wpa_printf(MSG_ERROR, "ctrl_iface: no memory for a %d B command", cmd_len + 1);
			va_end(ap);
			return NULL;
		}
		/* the reply's struct before the command runs: a command that ran
		 * is not reported as failed for the lack of it */
		ctrl_iface_resp_t *r = os_malloc(sizeof(ctrl_iface_resp_t));
		if (!r) {
			wpa_printf(MSG_ERROR, "ctrl_iface: no memory for a reply");
			os_free(cmd);
			va_end(ap);
			return NULL;
		}

		if (vsnprintf(cmd, cmd_len + 1, fmt, ap) > 0)
		{
			size_t reply_len = 0;
			char *reply = NULL;
			int i;

			ASSERT(_ctrl_iface_lock());

#if defined(INCLUDE_TRACE_WAKEUP)
#if !defined(INCLUDE_MEASURE_AIRTIME)
			wpa_printf(MSG_EXCESSIVE, "[%s] cmd: %s", __func__, cmd);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
#endif /* INCLUDE_TRACE_WAKEUP */

			for (i = 0 ; cmd[i] != ' ' && cmd[i] != '\0' ; i++)
				cmd[i] = toupper(cmd[i]);

			reply = wpa_supplicant_ctrl_iface_process(wpa_s, cmd, &reply_len);
			//wpa_printf(MSG_EXCESSIVE, "[%s] rep:0x%x len:%d", __func__, reply, reply_len);
			if (reply && reply_len > 0)
			{
				if (reply[reply_len - 1] == '\n')
					reply[--reply_len] = '\0'; /* remove new line */
				else
					reply[reply_len] = '\0';

#if defined(INCLUDE_TRACE_WAKEUP)
#if !defined(INCLUDE_MEASURE_AIRTIME)
				wpa_printf(MSG_EXCESSIVE, "reply_len: %d\n", reply_len);

				if (reply_len <= PRINT_BUFFER_SIZE){
					wpa_printf(MSG_EXCESSIVE, "reply: %s\n", reply);
				} else {
					for (i = 0; i < reply_len; i += PRINT_BUFFER_SIZE)
						wpa_printf(MSG_INFO, "%.*s", PRINT_BUFFER_SIZE, reply + i);
				}
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
#endif /* INCLUDE_TRACE_WAKEUP */

				resp = r;
				r = NULL;
				resp->len = -1;
				resp->msg = NULL;

				if (strcmp(reply, "OK") == 0)
					resp->len = 0;
				else if (strcmp(reply, "UNKNOWN COMMAND") == 0)
					resp->len = -ENOTSUP;
				else if (strcmp(reply, "FAIL-BUSY") == 0)
					resp->len = -EBUSY;
				else if (memcmp(reply, "FAIL", 4) != 0) {
					resp->len = reply_len;
					resp->msg = reply;
				}

				switch (resp->len)
				{
					case 0:
					case -EBUSY:
					case -ENOTSUP:
						os_free(reply);
						break;

					default:
						if (resp->len < 0) {
							os_free(reply);
							//os_free(resp);
							//resp = NULL;
						}
				}
			}
			ASSERT(_ctrl_iface_unlock());
		}

		os_free(r);	/* no reply came */
		os_free(cmd);
		va_end(ap);
	}

	return resp;
}

bool CTRL_IFACE_RESP_OK (ctrl_iface_resp_t *resp)
{
	bool ret = (resp && resp->len == 0) ? true : false;

	CTRL_IFACE_RESP_FREE(resp);

	return ret;
}

bool CTRL_IFACE_RESP_MSG (ctrl_iface_resp_t *resp)
{
	if (resp) {
		if (resp->msg) {
			if (resp->len > 0 && resp->len < 4096)
				return true;
			//wpa_printf(MSG_ERROR, "invalid resp->len (%d)", resp->len);
		}

		CTRL_IFACE_RESP_FREE(resp);
	}

	return false;
}

void CTRL_IFACE_RESP_FREE (ctrl_iface_resp_t *resp)
{
	if (resp) {
		if (resp->msg) {
			if (!(resp->len > 0 && resp->len < 4096))
				wpa_printf(MSG_ERROR, "invalid resp->len (%d)", resp->len);

			os_free(resp->msg);
		}

		os_free(resp);
	}
}

#if defined(INCLUDE_SOFT_AP)
struct hostapd_iface * wpas_nrc_get_ap_iface(struct wpa_supplicant *wpa_s)
{
	struct hostapd_iface *iface = NULL;
	if (wpa_s->ap_iface) {
		iface = wpa_s->ap_iface;
	}
	return iface;
}
#endif

/*
 * The network's sae_pwe for the driver (driver_nrc.c, the retention's AP
 * info): struct wpa_ssid is laid out by the hostap build options of the
 * application, which the library is not compiled with (a 2 MB application
 * has no DPP, its library has - members before sae_pwe; tool/abi_probe.py,
 * LIB_USE_GROUPS), so the member is read here, on the application's side.
 */
int wpas_nrc_ssid_sae_pwe(const struct wpa_ssid *ssid)
{
	return ssid->sae_pwe;
}

/* Our (Re)Assoc Request waits for its response (driver_nrc_rx.c) */
int wpas_nrc_assoc_pending(void *ctx)
{
	struct wpa_supplicant *wpa_s = ctx;

	return wpa_s && wpa_s->wpa_state == WPA_ASSOCIATING;
}

/* Neither connecting nor connected (driver_nrc.c scan) */
int wpas_nrc_idle(void *ctx)
{
	struct wpa_supplicant *wpa_s = ctx;

	return wpa_s && wpa_s->wpa_state < WPA_AUTHENTICATING;
}

int wpas_nrc_get_sae_state(struct wpa_supplicant *wpa_s)
{
	int state = -1;
#if defined(CONFIG_SME) && defined(CONFIG_SAE)	
		state = wpa_s->sme.sae.state;
#endif	
	return state;
}

/*
 * The auth control delay this STA's next Authentication frame waits, ms
 * (sme.c sme_nrc_auth_defer(): an eloop timer), taken from the LMAC's
 * precomputed delay (the scan's end) under the LMAC's own rules
 * (lmac_check_and_do_auth_control_delay()); the LMAC then holds nothing.
 * Published like the LMAC's own delay, for nrc_wifi_connect()'s timeout.
 * 0: none - the frame goes now, as before.
 */
uint32_t wpas_nrc_auth_control_defer(struct wpa_supplicant *wpa_s)
{
	uint32_t delay_ms = 0;
#if defined(INCLUDE_AUTH_CONTROL_PS) && defined(INCLUDE_AUTH_CONTROL_DEFER)
	struct nrc_wpa_if *intf = wpa_s ? (struct nrc_wpa_if *)wpa_s->drv_priv : NULL;

	if (!system_modem_api_auth_control_defer_on() ||
	    !intf || intf->is_ap || !system_modem_api_auth_control_delay_on(intf->vif_id))
		return 0;
	delay_ms = system_modem_api_get_auth_control_precomputed_delay();
	if (!delay_ms)
		return 0;
	system_modem_api_set_auth_control_precomputed_delay(0);
	/* over the PS threshold the scan's end slept it out (driver_nrc.c
	 * nrc_scan_done()); no threshold (0): waited awake here */
	if (system_modem_api_get_auth_control_ps() &&
	    delay_ms > system_modem_api_get_auth_control_ps())
		return 0;
	system_modem_api_set_auth_control_last_delay(xTaskGetTickCount() * portTICK_PERIOD_MS,
						     delay_ms);
#endif
	return delay_ms;
}

/***********************************************************************************************************/

struct ctrl_iface_priv* wpa_supplicant_ctrl_iface_init(struct wpa_supplicant *wpa_s)
{
	struct ctrl_iface_priv* priv = NULL;
	int vif_id = 0;

	if (!global_ctrl_if) {
		wpa_printf(MSG_ERROR, "Failed to init ctrl_iface.");
		return NULL;
	}

	if (_ctrl_iface_lock_init() != 0)
		return NULL;

	if (os_strcmp(NRC_WPA_INTERFACE_NAME_0, wpa_s->ifname) == 0)
		vif_id = 0;
	else if (os_strcmp(NRC_WPA_INTERFACE_NAME_1, wpa_s->ifname) == 0)
		vif_id = 1;
	else {
		wpa_printf(MSG_ERROR, "%s: Unknown interface name (%s)", __func__,
			wpa_s->ifname);
	}

	if(wpa_s->conf->ctrl_interface) {
		os_free(wpa_s->conf->ctrl_interface);
		wpa_s->conf->ctrl_interface = NULL;
	}

	priv = (struct ctrl_iface_priv *) os_zalloc(sizeof(*priv));

	if (!priv) {
		wpa_printf(MSG_ERROR, "Failed to allocate ctrl_iface");
		return NULL;
	}
	priv->wpa_s = wpa_s;
	global_ctrl_if->ctrl_if[vif_id] = priv;
	wpa_s->conf->ctrl_interface = (char *) priv;

	return priv;
}

void wpa_supplicant_ctrl_iface_deinit(struct wpa_supplicant *wpa_s,
														struct ctrl_iface_priv *priv)
{
	os_free(priv);

	_ctrl_iface_lock_deinit();
}

void wpa_supplicant_ctrl_iface_wait(struct ctrl_iface_priv *priv)
{
}

struct ctrl_iface_global_priv* wpa_supplicant_global_ctrl_iface_init(struct wpa_global *global)
{
	if (global_ctrl_if) {
		os_free(global_ctrl_if);
		global_ctrl_if = NULL;
	}

	global_ctrl_if = (struct ctrl_iface_global_priv *) os_zalloc(sizeof(*global_ctrl_if));

	if(!global_ctrl_if) {
		wpa_printf(MSG_ERROR, "Failed to allocate ctrl_iface global");
		return NULL;
	}

	if(global->params.ctrl_interface) {
		os_free(global->params.ctrl_interface);
		global->params.ctrl_interface = NULL;
	}
	global->params.ctrl_interface = (char *) global_ctrl_if;

	return global_ctrl_if;
}

void wpa_supplicant_global_ctrl_iface_deinit(struct ctrl_iface_global_priv *priv)
{
	os_free(priv);
}
