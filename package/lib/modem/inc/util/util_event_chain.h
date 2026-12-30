#ifndef UTIL_EVENT_CHAIN_H
#define UTIL_EVENT_CHAIN_H

int util_event_chain_register(const char *module_name, int event_id);
int util_event_chain_unregister(const char *module_name, int event_id);
int util_event_chain_run(const char *module_name, int event_id, void *param);
int util_event_chain_cb_register(const char *module_name, int event_id, void (*cb)(void *));
int util_event_chain_cb_unregister(const char *module_name, int event_id, void (*cb)(void *));

#endif /* UTIL_EVENT_CHAIN_H */