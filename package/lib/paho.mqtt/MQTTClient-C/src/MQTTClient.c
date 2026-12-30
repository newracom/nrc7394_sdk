/*******************************************************************************
 * Copyright (c) 2014, 2017 IBM Corp.
 *
 * All rights reserved. This program and the accompanying materials
 * are made available under the terms of the Eclipse Public License v1.0
 * and Eclipse Distribution License v1.0 which accompany this distribution.
 *
 * The Eclipse Public License is available at
 *    http://www.eclipse.org/legal/epl-v10.html
 * and the Eclipse Distribution License is available at
 *   http://www.eclipse.org/org/documents/edl-v10.php.
 *
 * Contributors:
 *   Allan Stockdill-Mander/Ian Craggs - initial API and implementation and/or initial documentation
 *   Ian Craggs - fix for #96 - check rem_len in readPacket
 *   Ian Craggs - add ability to set message handler separately #6
 *******************************************************************************/
#include "MQTTClient.h"

#include <stdio.h>
#include <string.h>
#include "nrc_sdk.h"
#include "util_trace.h"

#if defined(INCLUDE_MQTT_RECOVERY)
#if !defined(MAX_MQTT_RETENT_TOPICS)
#define MAX_MQTT_RETENT_TOPICS 5
#endif
#if !defined(MAX_MQTT_RETENT_TOPIC_LEN)
#define MAX_MQTT_RETENT_TOPIC_LEN 32
#endif
#define MQTT_RET_INFO_MAGIC       0x4D515452u /* "MQTR" */
#define MQTT_RET_INFO_VERSION     1u
struct mqtt_ret_info {
	uint32_t magic;
	uint16_t version;
	uint16_t struct_size;
	uint16_t topic_count;
	uint16_t topic_len;
	uint8_t ping_outstanding:1;
	uint8_t isconnected:1;
	uint8_t cleansession:1;
	uint8_t reserved:5;
	uint16_t next_packetid;
	uint32_t command_timeout_ms;
	uint32_t keepAliveInterval;
	struct rMessageHandlers
	{
		char topicFilter[MAX_MQTT_RETENT_TOPIC_LEN];
		void *fp;
	} messageHandlers[MAX_MQTT_RETENT_TOPICS];
} __attribute__ ((packed));
ATTR_RETENTION_INFO struct mqtt_ret_info mqtt_ret_info;
#endif

#if defined(INCLUDE_MQTT_RECOVERY)
static void MQTTInitializeRetention(void)
{
	if (mqtt_ret_info.magic == MQTT_RET_INFO_MAGIC &&
	    mqtt_ret_info.version == MQTT_RET_INFO_VERSION &&
	    mqtt_ret_info.struct_size == sizeof(mqtt_ret_info) &&
	    mqtt_ret_info.topic_count == MAX_MQTT_RETENT_TOPICS &&
	    mqtt_ret_info.topic_len == MAX_MQTT_RETENT_TOPIC_LEN) {
		return;
	}

	memset(&mqtt_ret_info, 0, sizeof(mqtt_ret_info));
	mqtt_ret_info.magic = MQTT_RET_INFO_MAGIC;
	mqtt_ret_info.version = MQTT_RET_INFO_VERSION;
	mqtt_ret_info.struct_size = sizeof(mqtt_ret_info);
	mqtt_ret_info.topic_count = MAX_MQTT_RETENT_TOPICS;
	mqtt_ret_info.topic_len = MAX_MQTT_RETENT_TOPIC_LEN;
	mqtt_ret_info.next_packetid = 1;

	nrc_usr_print("[MQTT] retention initialized version=%u topics=%u topic_len=%u\n",
		(unsigned)mqtt_ret_info.version,
		(unsigned)mqtt_ret_info.topic_count,
		(unsigned)mqtt_ret_info.topic_len);
}

static int mqtt_topic_bounded_len(const char *topic, int max_len)
{
	int i;

	for (i = 0; i < max_len; i++) {
		if (topic[i] == '\0') {
			return i;
		}
	}

	return max_len;
}

static int mqtt_retained_topic_is_valid(const char *topic, int max_len)
{
	int i;
	int len = mqtt_topic_bounded_len(topic, max_len);

	if (len <= 0 || len >= max_len) {
		return 0;
	}

	for (i = 0; i < len; i++) {
		if ((unsigned char)topic[i] < 0x20 || (unsigned char)topic[i] > 0x7e) {
			return 0;
		}
	}

	return 1;
}
#endif /* INCLUDE_MQTT_RECOVERY */

static int MQTTUpdateSubscription(MQTTClient* c, const char* topicFilter, messageHandler messageHandler)
{
    int rc = FAILURE;

#if defined(INCLUDE_MQTT_RECOVERY)
    int i = 0;

    if (messageHandler == NULL) {
        for (i = 0; i < MAX_MQTT_RETENT_TOPICS; ++i) {
            if (topicFilter == NULL ||
                strncmp(mqtt_ret_info.messageHandlers[i].topicFilter, topicFilter,
                sizeof(mqtt_ret_info.messageHandlers[i].topicFilter)) == 0) {
                mqtt_ret_info.messageHandlers[i].topicFilter[0] = '\0';
                mqtt_ret_info.messageHandlers[i].fp = NULL;
                if (topicFilter != NULL) {
                    nrc_usr_print("MQTT SUBS[%s] cleared\n", topicFilter);
                }
            }
        }
        rc = SUCCESS;
    } else {
        if (!topicFilter ||
            mqtt_topic_bounded_len(topicFilter,
                (int)sizeof(mqtt_ret_info.messageHandlers[0].topicFilter)) >=
                (int)sizeof(mqtt_ret_info.messageHandlers[0].topicFilter)) {
            nrc_usr_print("Failed to retent MQTT SUBS. Topic too long (max=%u)\n",
                (unsigned)(sizeof(mqtt_ret_info.messageHandlers[0].topicFilter) - 1));
            return FAILURE;
        }

        for (i = 0; i < MAX_MQTT_RETENT_TOPICS; ++i) {
            if (mqtt_ret_info.messageHandlers[i].fp &&
                !mqtt_retained_topic_is_valid(
                    mqtt_ret_info.messageHandlers[i].topicFilter,
                    sizeof(mqtt_ret_info.messageHandlers[i].topicFilter))) {
                mqtt_ret_info.messageHandlers[i].topicFilter[0] = '\0';
                mqtt_ret_info.messageHandlers[i].fp = NULL;
                nrc_usr_print("MQTT SUBS slot %d dropped (invalid retained topic)\n", i);
            }
        }

        for (i = 0; i < MAX_MQTT_RETENT_TOPICS; ++i) {
            if (strncmp(mqtt_ret_info.messageHandlers[i].topicFilter, topicFilter,
                sizeof(mqtt_ret_info.messageHandlers[i].topicFilter)) == 0) {
                /* A firmware update can move the callback while retaining the
                 * topic list. Rebind the existing topic instead of consuming
                 * another retention slot with a stale function pointer. */
                mqtt_ret_info.messageHandlers[i].fp = (void *) messageHandler;
                return SUCCESS;
            }
        }

        for (i = 0; i < MAX_MQTT_RETENT_TOPICS; ++i) {
            if (mqtt_ret_info.messageHandlers[i].fp == NULL) {
                strncpy(mqtt_ret_info.messageHandlers[i].topicFilter, topicFilter,
                    sizeof(mqtt_ret_info.messageHandlers[i].topicFilter) - 1);
                mqtt_ret_info.messageHandlers[i].topicFilter[
                    sizeof(mqtt_ret_info.messageHandlers[i].topicFilter) - 1] = '\0';
                mqtt_ret_info.messageHandlers[i].fp = (void *) messageHandler;
//                nrc_usr_print("MQTT SUBS[%s] retented\n", topicFilter);
                rc = SUCCESS;
                break;
            }
        }
        if (i == MAX_MQTT_RETENT_TOPICS) {
            nrc_usr_print("Failed to retent MQTT SUBS[%s]. Retention Full\n", topicFilter);
        }
    }
#endif /* INCLUDE_MQTT_RECOVERY */

    return rc;
}

static int MQTTIsSubscribed(MQTTClient* c, const char* topicFilter, messageHandler messageHandler)
{
    for (int i = 0; i < MAX_MESSAGE_HANDLERS; ++i)
    {
        if (c->messageHandlers[i].topicFilter != NULL &&
            strcmp(c->messageHandlers[i].topicFilter, topicFilter) == 0 &&
            c->messageHandlers[i].fp == messageHandler) {
            return 1;
        }
    }

    return 0;
}

static int MQTTRecoverSubscription(MQTTClient* c)
{
    int rc = FAILURE;

#if defined(INCLUDE_MQTT_RECOVERY)
    if (!mqtt_ret_info.isconnected || !c->ipstack->recovered) {
        return rc;
    }

    for (int i = 0; i < MAX_MQTT_RETENT_TOPICS; ++i) {
        if (mqtt_ret_info.messageHandlers[i].fp) {
            if (!mqtt_retained_topic_is_valid(
                mqtt_ret_info.messageHandlers[i].topicFilter,
                sizeof(mqtt_ret_info.messageHandlers[i].topicFilter))) {
                mqtt_ret_info.messageHandlers[i].topicFilter[0] = '\0';
                mqtt_ret_info.messageHandlers[i].fp = NULL;
                nrc_usr_print("MQTT SUBS slot %d dropped (invalid retained topic)\n", i);
                continue;
            }

            if (!MQTTIsSubscribed(c, mqtt_ret_info.messageHandlers[i].topicFilter,
                mqtt_ret_info.messageHandlers[i].fp)) {
                rc = MQTTSetMessageHandler(c, mqtt_ret_info.messageHandlers[i].topicFilter,
                    mqtt_ret_info.messageHandlers[i].fp);
                if (rc == SUCCESS) {
                    nrc_usr_print("MQTT SUBS[%s] recovered\n",
                        mqtt_ret_info.messageHandlers[i].topicFilter);
                }
            } else {
                rc = SUCCESS;
            }
        }
    }
#endif /* INCLUDE_MQTT_RECOVERY */

    return rc;
}

static int MQTTUpdateConnection(MQTTClient* c)
{
    int rc = FAILURE;

#if defined(INCLUDE_MQTT_RECOVERY)
    if (MQTTIsConnected(c)) {
        if (!mqtt_ret_info.isconnected) {
//            nrc_usr_print("MQTT connection retented\n");
        }
        mqtt_ret_info.ping_outstanding = c->ping_outstanding;
        mqtt_ret_info.isconnected = c->isconnected;
        mqtt_ret_info.cleansession = c->cleansession;
        mqtt_ret_info.keepAliveInterval = c->keepAliveInterval;
        mqtt_ret_info.next_packetid = c->next_packetid;
        mqtt_ret_info.command_timeout_ms = c->command_timeout_ms;
    } else {
        if (mqtt_ret_info.isconnected) {
            nrc_usr_print("MQTT connection cleared\n");
        }
        mqtt_ret_info.ping_outstanding = 0;
        mqtt_ret_info.isconnected = 0;
        mqtt_ret_info.cleansession = 0;
        mqtt_ret_info.keepAliveInterval = 0;
        mqtt_ret_info.next_packetid = 1;
        mqtt_ret_info.command_timeout_ms = 0;
    }
    rc = SUCCESS;
#endif /* INCLUDE_MQTT_RECOVERY */

    return rc;
}

static int MQTTRecoverConnection(MQTTClient* c)
{
    int rc = FAILURE;

#if defined(INCLUDE_MQTT_RECOVERY)
    if (!c->ipstack->recovered) {
        mqtt_ret_info.isconnected = 0;
        MQTTUpdateSubscription(c, NULL, NULL);
    }

    if (mqtt_ret_info.isconnected) {
        c->ping_outstanding = mqtt_ret_info.ping_outstanding;
        c->isconnected = mqtt_ret_info.isconnected;
        c->cleansession = mqtt_ret_info.cleansession;
        c->keepAliveInterval = mqtt_ret_info.keepAliveInterval;
        c->next_packetid = mqtt_ret_info.next_packetid;
        c->command_timeout_ms = mqtt_ret_info.command_timeout_ms;
        /*
         * After deep-sleep recovery, we do not have valid elapsed-time history for
         * last_sent/last_received. Arming full keepalive here can defer ping too long
         * across repeated recoveries and trigger broker timeout. Force near-term check.
         */
        TimerCountdown(&c->last_sent, 1);
        TimerCountdown(&c->last_received, 1);
        rc = SUCCESS;
        nrc_usr_print("MQTT connection recovered\n");
    }
#endif /* INCLUDE_MQTT_RECOVERY */

    return rc;
}

static void NewMessageData(MessageData* md, MQTTString* aTopicName, MQTTMessage* aMessage) {
    md->topicName = aTopicName;
    md->message = aMessage;
}


static int getNextPacketId(MQTTClient *c) {
    c->next_packetid = (c->next_packetid == MAX_PACKET_ID) ? 1 : c->next_packetid + 1;
    MQTTUpdateConnection(c);
    return c->next_packetid;
}

static int sendPacket(MQTTClient* c, int length, Timer* timer)
{
	int rc = FAILURE, sent = 0;
#if defined(INCLUDE_MQTT_FAST_CONN)
	while (sent < length)
	{
		rc = c->ipstack->mqttwrite(c->ipstack, &c->buf[sent], length, 0);
#else
	while (sent < length && !TimerIsExpired(timer))
	{
		rc = c->ipstack->mqttwrite(c->ipstack, &c->buf[sent], length, TimerLeftMS(timer));
#endif /* defined(INCLUDE_MQTT_FAST_CONN) */
		if (rc < 0){  // there was an error writing the data
			nrc_usr_print("%s sendPacket loop error %d %d %d\n", __func__, rc, sent, length);
			break;
		}
		sent += rc;
	}
	if (sent == length)
	{
		TimerCountdown(&c->last_sent, c->keepAliveInterval); // record the fact that we have successfully sent the packet
		rc = SUCCESS;
	}
	else
		rc = FAILURE;

	return rc;
}


/* Reception and application callbacks can consume the polling deadline.
 * Give protocol responses their own bounded send interval. */
static int sendResponse(MQTTClient* c, int length)
{
    Timer timer;

    TimerInit(&timer);
    TimerCountdownMS(&timer, c->command_timeout_ms);
    return sendPacket(c, length, &timer);
}


void MQTTClientInit(MQTTClient* c, Network* network, unsigned int command_timeout_ms,
		unsigned char* sendbuf, size_t sendbuf_size, unsigned char* readbuf, size_t readbuf_size)
{
    int i;
#if defined(INCLUDE_MQTT_RECOVERY)
    MQTTInitializeRetention();
#endif
    c->ipstack = network;

    for (i = 0; i < MAX_MESSAGE_HANDLERS; ++i)
        c->messageHandlers[i].topicFilter = 0;
    c->command_timeout_ms = command_timeout_ms;
    c->buf = sendbuf;
    c->buf_size = sendbuf_size;
    c->readbuf = readbuf;
    c->readbuf_size = readbuf_size;
    c->isconnected = 0;
    c->cleansession = 0;
    c->ping_outstanding = 0;
    c->defaultMessageHandler = NULL;
    c->next_packetid = 1;
    TimerInit(&c->last_sent);
    TimerInit(&c->last_received);
#if defined(MQTT_TASK)
    MutexInit(&c->mutex);
    c->thread.task = NULL;
    c->thread.stop_requested = pdFALSE;
    c->thread.stopped = pdTRUE;
#endif
}


static int decodePacket(MQTTClient* c, int* value, int timeout)
{
    unsigned char i;
    int multiplier = 1;
    int len = 0;
    const int MAX_NO_OF_REMAINING_LENGTH_BYTES = 4;

    *value = 0;
    do
    {
        int rc = MQTTPACKET_READ_ERROR;

        if (++len > MAX_NO_OF_REMAINING_LENGTH_BYTES)
        {
            rc = MQTTPACKET_READ_ERROR; /* bad data */
            goto exit;
        }
        rc = c->ipstack->mqttread(c->ipstack, &i, 1, timeout);
        if (rc != 1)
            goto exit;
        *value += (i & 127) * multiplier;
        multiplier *= 128;
    } while ((i & 128) != 0);
exit:
    return len;
}


static int readPacket(MQTTClient* c, Timer* timer)
{
    MQTTHeader header = {0};
    int len = 0;
    int rem_len = 0;

    /* 1. read the header byte.  This has the packet type in it */
    int rc = c->ipstack->mqttread(c->ipstack, c->readbuf, 1, TimerLeftMS(timer));
    if (rc != 1)
        goto exit;

    len = 1;
    /* 2. read the remaining length.  This is variable in itself */
    decodePacket(c, &rem_len, TimerLeftMS(timer));
    len += MQTTPacket_encode(c->readbuf + 1, rem_len); /* put the original remaining length back into the buffer */

    if (rem_len > (c->readbuf_size - len))
    {
        rc = BUFFER_OVERFLOW;
        goto exit;
    }

    /* 3. read the rest of the buffer using a callback to supply the rest of the data */
    if (rem_len > 0 && (rc = c->ipstack->mqttread(c->ipstack, c->readbuf + len, rem_len, TimerLeftMS(timer)) != rem_len)) {
        rc = 0;
        goto exit;
    }

    header.byte = c->readbuf[0];
    rc = header.bits.type;
    if (c->keepAliveInterval > 0)
        TimerCountdown(&c->last_received, c->keepAliveInterval); // record the fact that we have successfully received a packet
exit:
    return rc;
}


// assume topic filter and name is in correct format
// # can only be at end
// + and # can only be next to separator
static char isTopicMatched(char* topicFilter, MQTTString* topicName)
{
    char* curf = topicFilter;
    char* curn = topicName->lenstring.data;
    char* curn_end = curn + topicName->lenstring.len;

    while (*curf && curn < curn_end)
    {
        if (*curn == '/' && *curf != '/')
            break;
        if (*curf != '+' && *curf != '#' && *curf != *curn)
            break;
        if (*curf == '+')
        {   // skip until we meet the next separator, or end of string
            char* nextpos = curn + 1;
            while (nextpos < curn_end && *nextpos != '/')
                nextpos = ++curn + 1;
        }
        else if (*curf == '#')
            curn = curn_end - 1;    // skip until end of string
        curf++;
        curn++;
    };

    return (curn == curn_end) && (*curf == '\0');
}


int deliverMessage(MQTTClient* c, MQTTString* topicName, MQTTMessage* message)
{
    int i;
    int rc = FAILURE;

    // we have to find the right message handler - indexed by topic
    for (i = 0; i < MAX_MESSAGE_HANDLERS; ++i)
    {
        if (c->messageHandlers[i].topicFilter != 0 && (MQTTPacket_equals(topicName, (char*)c->messageHandlers[i].topicFilter) ||
                isTopicMatched((char*)c->messageHandlers[i].topicFilter, topicName)))
        {
            if (c->messageHandlers[i].fp != NULL)
            {
                MessageData md;
                NewMessageData(&md, topicName, message);
                c->messageHandlers[i].fp(&md);
                rc = SUCCESS;
            }
        }
    }

    if (rc == FAILURE && c->defaultMessageHandler != NULL)
    {
        MessageData md;
        NewMessageData(&md, topicName, message);
        c->defaultMessageHandler(&md);
        rc = SUCCESS;
    }

    return rc;
}


int keepalive(MQTTClient* c)
{
    int rc = SUCCESS;

    if (c->keepAliveInterval == 0)
        goto exit;

    if (TimerIsExpired(&c->last_sent) || TimerIsExpired(&c->last_received))
    {
        if (c->ping_outstanding)
            rc = FAILURE; /* PINGRESP not received in keepalive interval */
        else
        {
            Timer timer;
            TimerInit(&timer);
            TimerCountdownMS(&timer, 1000);
            int len = MQTTSerialize_pingreq(c->buf, c->buf_size);
            if (len > 0 && (rc = sendPacket(c, len, &timer)) == SUCCESS) { // send the ping packet
                c->ping_outstanding = 1;
                MQTTUpdateConnection(c);
            }
        }
    }

exit:
    return rc;
}


void MQTTCleanSession(MQTTClient* c)
{
    int i = 0;

    for (i = 0; i < MAX_MESSAGE_HANDLERS; ++i)
        c->messageHandlers[i].topicFilter = NULL;
    MQTTUpdateSubscription(c, NULL, NULL);
}


void MQTTCloseSession(MQTTClient* c)
{
    c->ping_outstanding = 0;
    c->isconnected = 0;
    MQTTUpdateConnection(c);
    if (c->cleansession)
        MQTTCleanSession(c);
}


int cycle(MQTTClient* c, Timer* timer)
{
    int len = 0,
        rc = SUCCESS;

    int packet_type = readPacket(c, timer);     /* read the socket, see what work is due */

    switch (packet_type)
    {
        default:
            /* no more data to read, unrecoverable. Or read packet fails due to unexpected network error */
            rc = packet_type;
            goto exit;
        case 0: /* timed out reading packet */
            break;
        case CONNACK:
        case PUBACK:
        case SUBACK:
        case UNSUBACK:
            break;
        case PUBLISH:
        {
            MQTTMessage msg;
            MQTTString topicName;
            int intQoS;
            msg.payloadlen = 0; /* this is a size_t, but deserialize publish sets this as int */
            if (MQTTDeserialize_publish(&msg.dup, &intQoS, &msg.retained, &msg.id, &topicName,
               (unsigned char**)&msg.payload, (int*)&msg.payloadlen, c->readbuf, c->readbuf_size) != 1)
                goto exit;
            msg.qos = (enum QoS)intQoS;
            deliverMessage(c, &topicName, &msg);
            if (msg.qos != QOS0)
            {
                if (msg.qos == QOS1)
                    len = MQTTSerialize_ack(c->buf, c->buf_size, PUBACK, 0, msg.id);
                else if (msg.qos == QOS2)
                    len = MQTTSerialize_ack(c->buf, c->buf_size, PUBREC, 0, msg.id);

                if (len <= 0)
                    rc = FAILURE;
                else
                    rc = sendResponse(c, len);
                if (rc == FAILURE)
                    goto exit; // there was a problem
            }
            break;
        }
        case PUBREC:
        case PUBREL:
        {
            unsigned short mypacketid;
            unsigned char dup, type;
            if (MQTTDeserialize_ack(&type, &dup, &mypacketid, c->readbuf, c->readbuf_size) != 1)
                rc = FAILURE;
            else if ((len = MQTTSerialize_ack(c->buf, c->buf_size,
                (packet_type == PUBREC) ? PUBREL : PUBCOMP, 0, mypacketid)) <= 0)
                rc = FAILURE;
            else if ((rc = sendResponse(c, len)) != SUCCESS) // send the PUBREL packet
                rc = FAILURE; // there was a problem
            if (rc == FAILURE)
                goto exit; // there was a problem
            break;
        }

        case PUBCOMP:
            break;
        case PINGRESP:
            c->ping_outstanding = 0;
            MQTTUpdateConnection(c);
            break;
    }

    if (keepalive(c) != SUCCESS) {
        //check only keepalive FAILURE status so that previous FAILURE status can be considered as FAULT
        rc = FAILURE;
    }

exit:
    if (rc == SUCCESS)
        rc = packet_type;
    else if (c->isconnected)
        MQTTCloseSession(c);

    return rc;
}


int MQTTYield(MQTTClient* c, int timeout_ms)
{
    int rc = SUCCESS;
    Timer timer;

    TimerInit(&timer);
    TimerCountdownMS(&timer, timeout_ms);

	  do
    {
        if (cycle(c, &timer) < 0)
        {
            rc = FAILURE;
            break;
        }
  	} while (!TimerIsExpired(&timer));

    return rc;
}

#if defined(NRC_MQTT_TLS_RECOVERY)
static int mqtt_rebind_subscriptions(MQTTClient *client,
        const char *const topics[], size_t required_count,
        size_t topic_count, messageHandler handler)
{
    bool present[MAX_MESSAGE_HANDLERS] = { false };
    size_t matched = 0;

    if (!required_count || required_count > topic_count ||
        topic_count > MAX_MESSAGE_HANDLERS || !handler)
        return FAILURE;

    /* Retained topic strings identify prior broker subscriptions. Rebuild
     * local callbacks and topic pointers from the current session only. */
    for (size_t i = 0; i < MAX_MQTT_RETENT_TOPICS; ++i) {
        const char *topic = mqtt_ret_info.messageHandlers[i].topicFilter;
        size_t j;

        if (!*topic)
            continue;
        if (!mqtt_retained_topic_is_valid(topic, MAX_MQTT_RETENT_TOPIC_LEN))
            return FAILURE;
        for (j = 0; j < topic_count && strcmp(topic, topics[j]) != 0; ++j)
            ;
        if (j == topic_count || present[j])
            return FAILURE;
        present[j] = true;
        ++matched;
    }

    /* The runtime set is mandatory. FOTA subscriptions are added as a group. */
    if (matched != required_count && matched != topic_count)
        return FAILURE;
    for (size_t i = 0; i < required_count; ++i) {
        if (!present[i])
            return FAILURE;
    }

    for (size_t i = 0; i < topic_count; ++i) {
        if (present[i] && MQTTSetMessageHandler(client, topics[i], handler) != SUCCESS)
            return FAILURE;
    }
    return SUCCESS;
}

int MQTTResumeRetained(MQTTClient *client, int timeout_ms,
                           const char *const topics[], size_t required_count,
                           size_t topic_count, messageHandler handler)
{
    Timer timer;
    if (MQTTRecoverConnection(client) != SUCCESS || !client->keepAliveInterval)
        return FAILURE;
    if (mqtt_rebind_subscriptions(client, topics, required_count,
                                       topic_count, handler) != SUCCESS) {
        nrc_usr_print("[MQTT-RETENTION] retained subscriptions do not match session\n");
        return FAILURE;
    }

    TimerInit(&timer);
    TimerCountdownMS(&timer, timeout_ms);
    client->ping_outstanding = 0;
    TimerCountdownMS(&client->last_sent, 0);
    if (keepalive(client) != SUCCESS || !client->ping_outstanding)
        return FAILURE;

    while (!TimerIsExpired(&timer)) {
        int type = cycle(client, &timer);
        if (type == PINGRESP && client->isconnected)
            return SUCCESS;
        if (type < 0)
            break;
    }
    return FAILURE;
}
#endif

int MQTTIsConnected(MQTTClient* client)
{
    return client->isconnected;
}

#if defined(INCLUDE_MQTT_FAST_CONN) || defined(INCLUDE_MQTT_RECOVERY)
extern bool isMQTTRun_flag;
#endif /* defined(INCLUDE_MQTT_FAST_CONN) */

void MQTTRun(void* parm)
{
#if defined(INCLUDE_MQTT_FAST_CONN) || defined(INCLUDE_MQTT_RECOVERY)
	isMQTTRun_flag = true;
#endif /* defined(INCLUDE_MQTT_FAST_CONN) */
	Timer timer;
	MQTTClient* c = (MQTTClient*)parm;

	TimerInit(&timer);

	while (!c->thread.stop_requested)
	{
#if defined(MQTT_TASK)
		MutexLock(&c->mutex);
#endif

#if !defined(INCLUDE_MEASURE_AIRTIME)
		TimerCountdownMS(&timer, 300); /* Don't wait too long if no traffic is incoming */
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
		cycle(c, &timer);
#if defined(MQTT_TASK)
		MutexUnlock(&c->mutex);
#endif
        vTaskDelay(pdMS_TO_TICKS(100));
	}

	c->thread.stopped = pdTRUE;
	c->thread.task = NULL;
	vTaskDelete(NULL);
}


#if defined(MQTT_TASK)
int MQTTStartTask(MQTTClient* client)
{
	if (!MQTTIsConnected(client)) {
		if (MQTTRecoverConnection(client) == SUCCESS) {
			MQTTRecoverSubscription(client);
		} else {
			nrc_usr_print("[%s] MQTTRecoverConnection fail\n", __func__);
		}
	}

	return ThreadStart(&client->thread, &MQTTRun, client);
}

int MQTTStopTask(MQTTClient* client)
{
	uint32_t elapsed_ms = 0u;

	if (client == NULL || client->thread.task == NULL)
		return FAILURE;

	client->thread.stop_requested = pdTRUE;
	while (!client->thread.stopped &&
	       elapsed_ms < 1000u) {
		vTaskDelay(pdMS_TO_TICKS(10u));
		elapsed_ms += 10u;
	}

	return client->thread.stopped ? SUCCESS : FAILURE;
}
#endif

int MQTTClientDeinit(MQTTClient* client)
{
	if (client == NULL) {
		return FAILURE;
	}

#if defined(MQTT_TASK)
	if (client->thread.task != NULL &&
	    MQTTStopTask(client) != SUCCESS)
		return FAILURE;
	MutexDestroy(&client->mutex);
#endif
	client->ipstack = NULL;
	return SUCCESS;
}


int waitfor(MQTTClient* c, int packet_type, Timer* timer)
{
    int rc = FAILURE;

    do
    {
        if (TimerIsExpired(timer))
            break; // we timed out
        rc = cycle(c, timer);
    }
    while (rc != packet_type && rc >= 0);

    return rc;
}

int MQTTConnectWithResults(MQTTClient* c, MQTTPacket_connectData* options, MQTTConnackData* data)
{


    Timer connect_timer;
    int rc = FAILURE;
    MQTTPacket_connectData default_options = MQTTPacket_connectData_initializer;
    int len = 0;
#if defined(MQTT_TASK)
    MutexLock(&c->mutex);
#endif

    if (c->isconnected) {/* don't send connect packet again if we are already connected */
        rc = SUCCESS;
        goto exit;
    }

    TimerInit(&connect_timer);
#if !defined(INCLUDE_MQTT_FAST_CONN)
    TimerCountdownMS(&connect_timer, c->command_timeout_ms);
#endif /* !defined(INCLUDE_MQTT_FAST_CONN) */

    if (options == 0)
        options = &default_options; /* set default options if none were supplied */

    c->keepAliveInterval = options->keepAliveInterval;
    c->cleansession = options->cleansession;
    TimerCountdown(&c->last_received, c->keepAliveInterval);
    if ((len = MQTTSerialize_connect(c->buf, c->buf_size, options)) <= 0) {
        nrc_usr_print("[%s] MQTTSerialize_connect error %d\n", __func__, len);
        goto exit;
    }

    if ((rc = sendPacket(c, len, &connect_timer)) != SUCCESS) {  // send the connect packet
        nrc_usr_print("[%s] SendPacket error %d\n", __func__, rc);
        goto exit; // there was a problem
    }
#if defined(INCLUDE_MQTT_FAST_CONN)
    TimerCountdownMS(&connect_timer, c->command_timeout_ms);
#endif /* defined(INCLUDE_MQTT_FAST_CONN) */
    // this will be a blocking call, wait for the connack
    if (waitfor(c, CONNACK, &connect_timer) == CONNACK)
    {
#if !defined(INCLUDE_MEASURE_AIRTIME)
        nrc_usr_print("[%s] CONNACK received\n", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
        data->rc = 0;
        data->sessionPresent = 0;
        if (MQTTDeserialize_connack(&data->sessionPresent, &data->rc, c->readbuf, c->readbuf_size) == 1)
            rc = data->rc;
        else
            rc = FAILURE;
    }
    else
        rc = FAILURE;

exit:

    if (rc == SUCCESS)
    {
        c->isconnected = 1;
        c->ping_outstanding = 0;
    } else {
		c->isconnected = 0;
	}
#if defined(MQTT_TASK)
    MutexUnlock(&c->mutex);
#endif

    return rc;
}


int MQTTConnect(MQTTClient* c, MQTTPacket_connectData* options)
{
    MQTTConnackData data;
    int rc = FAILURE;

    rc = MQTTConnectWithResults(c, options, &data);
    MQTTUpdateConnection(c);

    return rc;
}


int MQTTSetMessageHandler(MQTTClient* c, const char* topicFilter, messageHandler messageHandler)
{
    int rc = FAILURE;
    int i = -1;

    /* first check for an existing matching slot */
    for (i = 0; i < MAX_MESSAGE_HANDLERS; ++i)
    {
        if (c->messageHandlers[i].topicFilter != NULL && strcmp(c->messageHandlers[i].topicFilter, topicFilter) == 0)
        {
            if (messageHandler == NULL) /* remove existing */
            {
                c->messageHandlers[i].topicFilter = NULL;
                c->messageHandlers[i].fp = NULL;
            }
            rc = SUCCESS; /* return i when adding new subscription */
            break;
        }
    }
    /* if no existing, look for empty slot (unless we are removing) */
    if (messageHandler != NULL) {
        if (rc == FAILURE)
        {
            for (i = 0; i < MAX_MESSAGE_HANDLERS; ++i)
            {
                if (c->messageHandlers[i].topicFilter == NULL)
                {
                    rc = SUCCESS;
                    break;
                }
            }
        }
        if (i < MAX_MESSAGE_HANDLERS)
        {
            c->messageHandlers[i].topicFilter = topicFilter;
            c->messageHandlers[i].fp = messageHandler;
        }
    }
    return rc;
}


int MQTTSubscribeWithResults(MQTTClient* c, const char* topicFilter, int qos,
       messageHandler messageHandler, MQTTSubackData* data)
{
    //int rc = FAILURE;
    int rc = 1;
    Timer timer;
    int len = 0;
    MQTTString topic = MQTTString_initializer;
    topic.cstring = (char *)topicFilter;

#if defined(MQTT_TASK)
	MutexLock(&c->mutex);
#endif

	if (!c->isconnected)
	    goto exit;

    if (MQTTIsSubscribed(c, topicFilter, messageHandler)) {
        rc = SUCCESS;
        goto exit;
    }

    TimerInit(&timer);
#if !defined(INCLUDE_MQTT_FAST_CONN)
    TimerCountdownMS(&timer, c->command_timeout_ms);
#endif /* !defined(INCLUDE_MQTT_FAST_CONN) */

    len = MQTTSerialize_subscribe(c->buf, c->buf_size, 0, getNextPacketId(c), 1, &topic, &qos);
    if (len <= 0)
	{
		rc = 2;
        goto exit;
	}

    if ((rc = sendPacket(c, len, &timer)) != SUCCESS) // send the subscribe packet
	{
		rc = 3;
        goto exit;             // there was a problem
	}

#if defined(INCLUDE_MQTT_FAST_CONN)
    TimerCountdownMS(&timer, c->command_timeout_ms);
#endif /* defined(INCLUDE_MQTT_FAST_CONN) */
    if (waitfor(c, SUBACK, &timer) == SUBACK)      // wait for suback
    {
#if !defined(INCLUDE_MEASURE_AIRTIME)
        nrc_usr_print("[%s] SUBACK received\n", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
        int count = 0;
        unsigned short mypacketid;
        int grantedQoS = QOS0;  /* the deserializer writes an int; enum QoS is 1 byte (short enums) */
        data->grantedQoS = QOS0;
        if (MQTTDeserialize_suback(&mypacketid, 1, &count, &grantedQoS, c->readbuf, c->readbuf_size) == 1)
        {
            data->grantedQoS = (enum QoS)grantedQoS;
            if (data->grantedQoS != 0x80)
                rc = MQTTSetMessageHandler(c, topicFilter, messageHandler);
        }
    }
    else
        rc = 4;
        //rc = FAILURE;

exit:
    //if (rc != SUCCESS)
        //MQTTCloseSession(c);

#if defined(MQTT_TASK)
	MutexUnlock(&c->mutex);
#endif

    return rc;
}


int MQTTSubscribe(MQTTClient* c, const char* topicFilter, enum QoS qos,
       messageHandler messageHandler)
{
    MQTTSubackData data;
    int rc = FAILURE;

    rc = MQTTSubscribeWithResults(c, topicFilter, qos, messageHandler, &data);
    if (rc == SUCCESS) {
        MQTTUpdateSubscription(c, topicFilter, messageHandler);
    }

    return rc;
}

int MQTTSubscribeMany(MQTTClient* c, int count, const char* topicFilters[],
       enum QoS qos, messageHandler messageHandler)
{
    const char* pendingFilters[MAX_MESSAGE_HANDLERS];
    MQTTString topics[MAX_MESSAGE_HANDLERS] = {0};
    int requestedQoSs[MAX_MESSAGE_HANDLERS];
    int grantedQoSs[MAX_MESSAGE_HANDLERS];
    int pendingCount = 0;
    int grantedCount = 0;
    int handlersSet = 0;
    int rc = 1;
    int len;
    Timer timer;
    unsigned short packetid;

    if (!c || !topicFilters || !messageHandler ||
        count <= 0 || count > MAX_MESSAGE_HANDLERS)
        return FAILURE;

#if defined(MQTT_TASK)
    MutexLock(&c->mutex);
#endif

    if (!c->isconnected)
        goto exit;

    for (int i = 0; i < count; ++i) {
        if (!topicFilters[i] || topicFilters[i][0] == '\0')
            goto exit;
        if (MQTTIsSubscribed(c, topicFilters[i], messageHandler))
            continue;

        pendingFilters[pendingCount] = topicFilters[i];
        topics[pendingCount].cstring = (char *)topicFilters[i];
        requestedQoSs[pendingCount] = qos;
        pendingCount++;
    }

    if (pendingCount == 0) {
        rc = SUCCESS;
        goto exit;
    }

    TimerInit(&timer);
#if !defined(INCLUDE_MQTT_FAST_CONN)
    TimerCountdownMS(&timer, c->command_timeout_ms);
#endif

    packetid = getNextPacketId(c);
    len = MQTTSerialize_subscribe(c->buf, c->buf_size, 0, packetid,
                                  pendingCount, topics, requestedQoSs);
    if (len <= 0) {
        rc = 2;
        goto exit;
    }

    if (sendPacket(c, len, &timer) != SUCCESS) {
        rc = 3;
        goto exit;
    }

#if defined(INCLUDE_MQTT_FAST_CONN)
    TimerCountdownMS(&timer, c->command_timeout_ms);
#endif
    if (waitfor(c, SUBACK, &timer) != SUBACK) {
        rc = 4;
        goto exit;
    }

#if !defined(INCLUDE_MEASURE_AIRTIME)
    nrc_usr_print("[%s] SUBACK received for %d topics\n",
                  __func__, pendingCount);
#endif
    if (MQTTDeserialize_suback(&packetid, pendingCount, &grantedCount,
                               grantedQoSs, c->readbuf,
                               c->readbuf_size) != 1 ||
        grantedCount != pendingCount) {
        rc = 5;
        goto exit;
    }

    for (int i = 0; i < pendingCount; ++i) {
        if (grantedQoSs[i] == SUBFAIL ||
            MQTTSetMessageHandler(c, pendingFilters[i], messageHandler) != SUCCESS) {
            rc = 6;
            goto rollback_handlers;
        }
        handlersSet++;
    }

    for (int i = 0; i < pendingCount; ++i)
        MQTTUpdateSubscription(c, pendingFilters[i], messageHandler);
    rc = SUCCESS;
    goto exit;

rollback_handlers:
    for (int i = 0; i < handlersSet; ++i)
        MQTTSetMessageHandler(c, pendingFilters[i], NULL);

exit:
#if defined(MQTT_TASK)
    MutexUnlock(&c->mutex);
#endif
    return rc;
}


int MQTTUnsubscribe(MQTTClient* c, const char* topicFilter)
{
    int rc = FAILURE;
    Timer timer;
    MQTTString topic = MQTTString_initializer;
    topic.cstring = (char *)topicFilter;
    int len = 0;

#if defined(MQTT_TASK)
	MutexLock(&c->mutex);
#endif

	if (!c->isconnected)
		goto exit;

    TimerInit(&timer);
    TimerCountdownMS(&timer, c->command_timeout_ms);

    if ((len = MQTTSerialize_unsubscribe(c->buf, c->buf_size, 0, getNextPacketId(c), 1, &topic)) <= 0)
        goto exit;
    if ((rc = sendPacket(c, len, &timer)) != SUCCESS) // send the subscribe packet
        goto exit; // there was a problem

    if (waitfor(c, UNSUBACK, &timer) == UNSUBACK)
    {
        unsigned short mypacketid;  // should be the same as the packetid above
        if (MQTTDeserialize_unsuback(&mypacketid, c->readbuf, c->readbuf_size) == 1)
        {
            /* remove the subscription message handler associated with this topic, if there is one */
            MQTTSetMessageHandler(c, topicFilter, NULL);
            MQTTUpdateSubscription(c, topicFilter, NULL);
        }
    }
    else
        rc = FAILURE;

exit:
    if (rc == FAILURE)
        MQTTCloseSession(c);

#if defined(MQTT_TASK)
	MutexUnlock(&c->mutex);
#endif

    return rc;
}


int MQTTPublish(MQTTClient* c, const char* topicName, MQTTMessage* message)
{
    int rc = FAILURE;
    Timer timer;
    MQTTString topic = MQTTString_initializer;
    topic.cstring = (char *)topicName;
    int len = 0;

#if defined(MQTT_TASK)
	MutexLock(&c->mutex);
#endif

	if (!c->isconnected)
		goto exit;

    TimerInit(&timer);
#if !defined(INCLUDE_MQTT_FAST_CONN)
    TimerCountdownMS(&timer, c->command_timeout_ms);
#endif /* !defined(INCLUDE_MQTT_FAST_CONN) */

    if (message->qos == QOS1 || message->qos == QOS2)
        message->id = getNextPacketId(c);

    len = MQTTSerialize_publish(c->buf, c->buf_size, 0, message->qos, message->retained, message->id,
              topic, (unsigned char*)message->payload, message->payloadlen);
    if (len <= 0)
        goto exit;

    if ((rc = sendPacket(c, len, &timer)) != SUCCESS) // send the subscribe packet
        goto exit; // there was a problem

#if defined(INCLUDE_MQTT_FAST_CONN)
    TimerCountdownMS(&timer, c->command_timeout_ms);
#endif /* defined(INCLUDE_MQTT_FAST_CONN) */
    if (message->qos == QOS1)
    {
        if (waitfor(c, PUBACK, &timer) == PUBACK)
        {
#if !defined(INCLUDE_MEASURE_AIRTIME)
            nrc_usr_print("[%s] PUBACK received\n", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
            unsigned short mypacketid;
            unsigned char dup, type;
            if (MQTTDeserialize_ack(&type, &dup, &mypacketid, c->readbuf, c->readbuf_size) != 1)
                rc = FAILURE;
        }
        else
            rc = FAILURE;
    }
    else if (message->qos == QOS2)
    {
        if (waitfor(c, PUBCOMP, &timer) == PUBCOMP)
        {
#if !defined(INCLUDE_MEASURE_AIRTIME)
            nrc_usr_print("[%s] PUBCOMP received\n", __func__);
#endif /* !defined(INCLUDE_MEASURE_AIRTIME) */
            unsigned short mypacketid;
            unsigned char dup, type;
            if (MQTTDeserialize_ack(&type, &dup, &mypacketid, c->readbuf, c->readbuf_size) != 1)
                rc = FAILURE;
        }
        else
            rc = FAILURE;
    }

exit:
    //if (rc == FAILURE)
        //MQTTCloseSession(c);

#if defined(MQTT_TASK)
	MutexUnlock(&c->mutex);
#endif

    return rc;
}


int MQTTDisconnect(MQTTClient* c)
{
    int rc = FAILURE;
    Timer timer;     // we might wait for incomplete incoming publishes to complete
    int len = 0;

#if defined(MQTT_TASK)
	MutexLock(&c->mutex);
#endif

    TimerInit(&timer);
    TimerCountdownMS(&timer, c->command_timeout_ms);

    len = MQTTSerialize_disconnect(c->buf, c->buf_size);
    if (len > 0)
        rc = sendPacket(c, len, &timer);            // send the disconnect packet
    MQTTCloseSession(c);

#if defined(MQTT_TASK)
	MutexUnlock(&c->mutex);
#endif

    return rc;
}
