# sample_w5500_eth

**This is reference/sample code, not a production-ready implementation.**
Companies building a product on top of it must review and harden the
web configuration service below before shipping, not use it as-is.

## web_service.c: known limitations

The built-in HTTP configuration server (`GET /`, `GET /update_settings`)
has no authentication: any device that can reach it on the network can
read or change the Wi-Fi configuration. This is acceptable for a
quick-start demo on an isolated bench network, but is not something a
shipping product should expose as-is. This SDK sample does not provide
any access control for it - adding one (e.g. a setup token, restricting
the service to the device's own SoftAP interface, or disabling it
outside of a provisioning window) is the integrating company's own
responsibility before shipping a product built on this sample.

The other endpoints are unauthenticated `GET`s as well, and some do more
than read settings:

- `GET /scan`: the radio leaves its channel for up to 30 s
  (`WEB_SCAN_TIMEOUT_MS`), so bridged traffic stops meanwhile.
- `GET /chscan`: a CCA survey of every channel (`nrc_wifi_softap_get_best_ch`,
  100 ms a channel): the radio leaves its channel for that time too.
- `GET /stations`: the MAC and RSSI of every connected station.
- `GET /rebooting`: one request reboots the device.

Being plain `GET`s, any web page a user on the same LAN merely opens can
send them on that user's behalf (CSRF): `<img src="http://<device>/rebooting">`
is enough. Access control and a non-`GET` method for anything that acts are
part of the hardening above.

The Wi-Fi password is never shown as plaintext in the `GET /` page,
since it is unauthenticated: `WIFI_PASSWORD_SUBST` in
`wifi_value()` shows a fixed-length `*` placeholder instead when a
password is set (empty only if none is set) - fixed length, not the real
password's length, so the page does not leak that either.
`update_settings_handler` treats that placeholder, or an empty
submission, as "leave the password unchanged" - so editing any other
setting does not need the password retyped and does not wipe it.

`setting.html`'s form submits with `method="get"`, so a newly entered
password (or any other field) is carried in the URL query string, not
the request body. That means it can end up in browser history and in
any HTTP proxy/access logs between the browser and the device. Switching
to `method="post"` would need a corresponding change in
`update_settings_handler` (it currently reads only the URL query, via
`httpd_req_get_url_query_str`) - not done here, flagged for the
integrating company to address if it matters for their deployment.

## How the page is served

`setting.html` is not kept in RAM. `gen_setting_html.sh` (run by the Makefile
when the page is newer than `setting_html_bin.h`; it needs `od` and `sed`)
turns it into a C array, and `GET /` sends it from flash in pieces, each
`%%NAME%%` placeholder as the value of that setting (`wifi_value()`): the
browser gets the same HTML as when the page was decompressed into RAM and the
placeholders were replaced there, as a chunked response. A quote, a backslash,
`<` or a control character in a string value (an SSID) goes out as `\xNN`;
such a value used to end the string or the script, and the page did not load.

The page's table of countries and channels (`%%WIFI_CHANNELS%%`) is not in
the page: `send_channels()` writes it from the firmware's own channel tables
when the page is asked for, so a channel or a country added to the firmware
is on the page without a change to this sample. A country with no channel
(the deprecated ones) is not offered. The form carries the bandwidth (`bw`)
with the frequency (`channel`): a frequency the table has with two bandwidths
can be chosen with either, and the server takes the pair only if it is one of
the country's. A request without `bw` sets the frequency alone, as before. A unit whose saved country is not in the
table still shows it, with its saved channel.

Station mode: the channel is "Auto" (channel 0: every channel of the country
is scanned) unless one is chosen. "Search" asks `/scan` for the APs in range
and fills the SSID and the security of the one chosen; an AP with a hidden
SSID is not listed, its SSID is typed in. Several APs may have the same SSID:
"only the AP chosen above" saves that AP's address (`bssid`) and the station
joins no other; empty, it joins any AP of that SSID. A scan takes the radio
off its channel for a few seconds, so it runs only when the button asks.

AP mode: the channel "Auto" (channel 0) takes, at each start, the least busy
channel of the bandwidth chosen, or of any bandwidth ("Any"); the page shows
the one in use. The scan lengthens the start (100 ms a channel), and the
stations must be on "Auto" too, the channel being another at a later start.
If the scan gives nothing, the AP starts on the country's first channel of
that bandwidth (`pick_channel()`, wifi_service.c).

"Scan channels" asks `/chscan` for the least busy channels of the bandwidth
chosen (of any, on "Any") and lists them with how busy each is; the one
chosen becomes the channel. The AP sends nothing during the scan (100 ms a
channel), so it runs only when the button asks. "Connected stations" asks
`/stations` and lists the stations joined to the AP (address, AID, RSSI,
SNR, MCS).

AP mode: "SSID broadcast" (`hide_ssid`) hides the SSID from the beacon; the
stations must then be given it.

`update_settings_handler` takes a 2 KB work buffer for the request only (the
query string, at most `HTTPD_MAX_URI_LEN`, and its answer).

## Build settings of this sample

- `HTTPD_MAX_URI_LEN=1024` (Makefile; the HTTP server's own is 512): the
  settings form is a GET, so every field is in the request line, and a
  63-character passphrase with a 32-character SSID does not fit 512 bytes.
- `W5500_ETH_MAX_DEVICES` (Makefile, 32): the most devices on each side of the
  bridge. It sizes the ARP table (`ARP_TABLE_SIZE`, one entry each; the SDK's
  own size is 100) and the bridge's address table
  (`NRC_ETH_BRIDGE_FDB_DYNAMIC`, both sides, so twice the number; the SDK's own
  size is 128). An address that finds no room in the bridge's table is not
  learned and frames to it go out of both ports. `make W5500_ETH_MAX_DEVICES=n`
  (at most 127) changes it.
- `W5500_ETH_NAT_ENTRIES` (Makefile, 32): the NAT's tables, used in network
  mode 1 (`WIFI_NETWORK_MODE`, the factory default until a first save from the
  page sets bridge mode): the TCP, UDP and ICMP flows it follows at a time,
  each (`LWIP_NAT_TCP_MAX`, `LWIP_NAT_UDP_MAX`, `LWIP_NAT_ICMP4_MAX`; the SDK's
  own size is 64 of each). A new flow past that takes the place of the oldest
  one. `make W5500_ETH_NAT_ENTRIES=n` changes it.

## IPv6

Build with the `ipv6` alias
(`make select target=nrc7394.sdk.release+ipv6 APP_NAME=sample_w5500_eth`,
then `make clean` and `make`: a change of the alias needs the clean). In
bridge mode IPv6 frames are then forwarded between Ethernet and HaLow, and
the bridge takes a link-local address and one from the router's
advertisements (SLAAC), with either IPv4 setting (DHCP or static). NAT mode
forwards IPv4 only. The boot log says which the firmware is (`IPv6: ...`).
