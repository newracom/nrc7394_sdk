/*
 * iperf, Copyright (c) 2014, The Regents of the University of
 * California, through Lawrence Berkeley National Laboratory (subject
 * to receipt of any required approvals from the U.S. Dept. of
 * Energy).  All rights reserved.
 *
 * If you have questions about your rights to use or distribute this
 * software, please contact Berkeley Lab's Technology Transfer
 * Department at TTD@lbl.gov.
 *
 * NOTICE.  This software is owned by the U.S. Department of Energy.
 * As such, the U.S. Government has been granted for itself and others
 * acting on its behalf a paid-up, nonexclusive, irrevocable,
 * worldwide license in the Software to reproduce, prepare derivative
 * works, and perform publicly and display publicly.  Beginning five
 * (5) years after the date permission to assert copyright is obtained
 * from the U.S. Department of Energy, and subject to any subsequent
 * five (5) year renewals, the U.S. Government is granted for itself
 * and others acting on its behalf a paid-up, nonexclusive,
 * irrevocable, worldwide license in the Software to reproduce,
 * prepare derivative works, distribute copies to the public, perform
 * publicly and display publicly, and to permit others to do so.
 *
 * This code is distributed under a BSD style license, see the LICENSE
 * file for complete information.
 */
#ifndef __IPERF3_H
#define __IPERF3_H

#include <stdint.h>
#include "iperf3_timer.h"
#include "queue.h"
#include "cJSON.h"
#include "timers.h"

#define strdup		iperf3_strdup
extern char	*iperf3_strdup(const char *);


typedef uint64_t iperf3_size_t;

struct iperf3_interval_results
{
    iperf3_size_t bytes_transferred; /* bytes transfered in this interval */
    struct timeval interval_start_time;
    struct timeval interval_end_time;
    float     interval_duration;

    /* for UDP */
    int       interval_packet_count;
    int       interval_outoforder_packets;
    int       interval_cnt_error;
    int       packet_count;
    double    jitter;
    int       outoforder_packets;
    int       cnt_error;

    int omitted;
    /* Just placeholders, never accessed. */
    char *tcpInfo;
    int interval_retrans;
    int interval_sacks;
    int snd_cwnd;
    TAILQ_ENTRY(iperf3_interval_results) irlistentries;
    void     *custom_data;
};

struct iperf3_stream_result
{
    iperf3_size_t bytes_received;
    iperf3_size_t bytes_sent;
    iperf3_size_t bytes_received_this_interval;
    iperf3_size_t bytes_sent_this_interval;
    int stream_prev_total_retrans;
    int stream_retrans;
    int stream_prev_total_sacks;
    int stream_sacks;
    struct timeval start_time;
    struct timeval end_time;
    TAILQ_HEAD(irlisthead, iperf3_interval_results) interval_results;
    void     *data;
};

#define COOKIE_SIZE 37		/* size of an ascii uuid */
struct iperf3_settings
{
    int       domain;               /* AF_INET or AF_INET6 */
    int       socket_bufsize;       /* window size for TCP */
    int       blksize;              /* size of read/writes (-l) */
    uint64_t  rate;                 /* target data rate */
    int       burst;                /* packets per burst */
    int       mss;                  /* for TCP MSS */
    int       ttl;                  /* IP TTL option */
    int       tos;                  /* type of service bit */
    int       flowlabel;            /* IPv6 flow label */
    iperf3_size_t bytes;             /* number of bytes to send */
    int       blocks;               /* number of blocks (packets) to send */
    char      unit_format;          /* -f */
};

struct iperf3_test;

struct iperf3_stream
{
    struct iperf3_test* test;

    /* configurable members */
    int       local_port;
    int       remote_port;
    int       socket;
    int       id;
	/* XXX: is settings just a pointer to the same struct in iperf3_test? if not,
		should it be? */
    struct iperf3_settings *settings;	/* pointer to structure settings */

    /* non configurable members */
    struct iperf3_stream_result *result;	/* structure pointer to result */
    Timer     *send_timer;
    int       green_light;
    char      *buffer;		/* data to send, mmapped */

    /*
     * for udp measurements - This can be a structure outside stream, and
     * stream can have a pointer to this
     */
    int       packet_count;
    int       omitted_packet_count;
    double    jitter;
    double    prev_transit;
    int       outoforder_packets;
    int       cnt_error;
    uint64_t  target;

    struct sockaddr_storage local_addr;
    struct sockaddr_storage remote_addr;

    int       (*rcv) (struct iperf3_stream * stream);
    int       (*snd) (struct iperf3_stream * stream);

    /* chained send/receive routines for -F mode */
    int       (*rcv2) (struct iperf3_stream * stream);
    int       (*snd2) (struct iperf3_stream * stream);

//    struct iperf3_stream *next;
    SLIST_ENTRY(iperf3_stream) streams;

    void     *data;
};

struct protocol {
    int       id;
    char      *name;
    int       (*_accept)(struct iperf3_test *);
    int       (*_listen)(struct iperf3_test *);
    int       (*_connect)(struct iperf3_test *);
    int       (*_send)(struct iperf3_stream *);
    int       (*_recv)(struct iperf3_stream *);
    int       (*_init)(struct iperf3_test *);
    SLIST_ENTRY(protocol) protocols;
};

struct iperf3_textline {
    char *line;
    TAILQ_ENTRY(iperf3_textline) textlineentries;
};

struct iperf3_test
{
#if defined(CONFIG_SUPPORT_RTOS)
	int print_thread_list;
	int exit_thread_id;
#endif

    char      role;                             /* 'c' lient or 's' erver */
    int       sender;                           /* client & !reverse or server & reverse */
    int       sender_has_retransmits;
    struct protocol *protocol;
    signed char state;
    char     *server_hostname;                  /* -c option */
    char     *bind_address;                     /* -B option */
    int       server_port;
    int       omit;                             /* duration of omit period (-O flag) */
    int       duration;                         /* total duration of test (-t flag) */
    int       affinity, server_affinity;	/* -A option */
    char     *title;				/* -T option */
    char     *congestion;			/* -C option */

    int       ctrl_sck;
    int       listener;
    int       prot_listener;

    /* boolean variables for Options */
    int       daemon;                           /* -D option */
    int       one_off;                          /* -1 option */
    int       rcv_timeout_ms;                   /* --rcv-timeout, 0: default */
    struct timeval last_rx;                   /* receiver: last data */
    int       no_delay;                         /* -N option */
    int       reverse;                          /* -R option */
    int	      verbose;                          /* -V option - verbose mode */
    int	      json_output;                      /* -J option - JSON output */
    int	      zerocopy;                         /* -Z option - use sendfile */
    int       debug;				/* -d option - enable debug */
    int	      get_server_output;		/* --get-server-output */

    int	      multisend;

    /* Select related parameters */
    int       max_fd;
    fd_set    read_set;                         /* set of read sockets */
    fd_set    write_set;                        /* set of write sockets */

    /* Interval related members */
    int       omitting;
    double    stats_interval;
    double    reporter_interval;
    void      (*stats_callback) (struct iperf3_test *);
    void      (*reporter_callback) (struct iperf3_test *);
    Timer     *omit_timer;
    Timer     *timer;
    int        done;
    Timer     *stats_timer;
    Timer     *reporter_timer;

    double cpu_util[3];                            /* cpu utilization of the test - total, user, system */
    double remote_cpu_util[3];                     /* cpu utilization for the remote host/client - total, user, system */

    int       num_streams;                      /* total streams in the test (-P) */

    iperf3_size_t bytes_sent;
    int       blocks_sent;
    char      cookie[COOKIE_SIZE];
//    struct iperf3_stream *streams;               /* pointer to list of struct stream */
    SLIST_HEAD(slisthead, iperf3_stream) streams;
    struct iperf3_settings *settings;

    SLIST_HEAD(plisthead, protocol) protocols;

    /* callback functions */
    void      (*on_new_stream)(struct iperf3_stream *);
    void      (*on_test_start)(struct iperf3_test *);
    void      (*on_connect)(struct iperf3_test *);
    void      (*on_test_finish)(struct iperf3_test *);

    /* cJSON handles for use when in -J mode */\
    cJSON *json_top;
    cJSON *json_start;
    cJSON *json_connected;
    cJSON *json_intervals;
    cJSON *json_end;

    /* Server output (use on client side only) */
    char *server_output_text;
    cJSON *json_server_output;

    /* Server output (use on server side only) */
    TAILQ_HEAD(iperf3_textlisthead, iperf3_textline) server_output_list;

};

/* default settings */
#define PORT 5201  /* default port to listen on (don't use the same port as iperf2) */
#define uS_TO_NS 1000
#define SEC_TO_US 1000000LL
#define UDP_RATE (1024 * 1024) /* 1 Mbps */
#define OMIT 0 /* seconds */
#define DURATION 10 /* seconds */

#define SEC_TO_NS 1000000000LL	/* too big for enum/const on some platforms */
#define MAX_RESULT_STRING 4096

/* constants for command line arg sanity checks */
#define MB (1024 * 1024)
#define MAX_TCP_BUFFER (512 * MB)
#define MAX_BLOCKSIZE MB
/* Maximum size UDP send is (64K - 1) - IP and UDP header sizes */
#define MAX_UDP_BLOCKSIZE (65535 - 8 - 20)
#define MIN_INTERVAL ((double)0.1)
#define MAX_INTERVAL ((double)60.0)
#define MAX_TIME 86400
#define MAX_BURST 1000
#define MAX_MSS (9 * 1024)
#define MAX_STREAMS 128

/* Define to the sub-directory where libtool stores uninstalled libraries. */
#define LT_OBJDIR ".libs/"

/* Name of package */
#define PACKAGE "iperf"

/* Define to the address where bug reports for this package should be sent. */
#define PACKAGE_BUGREPORT "https://github.com/esnet/iperf"

/* Define to the full name of this package. */
#define PACKAGE_NAME "iperf"

/* Define to the full name and version of this package. */
#define PACKAGE_STRING "iperf 3.0.11"

/* Define to the one symbol short name of this package. */
#define PACKAGE_TARNAME "iperf"

/* Define to the home page for this package. */
#define PACKAGE_URL "http://software.es.net/iperf/"

/* Define to the version of this package. */
#define PACKAGE_VERSION "3.0.11"

/* Version number of package */
#define VERSION "3.0.11"

/* Use static hostname for cookie */
#define MAKE_COOKIE_USE_STATIC_HOSTNAME 1

extern int iperf3_gettimeofday(struct timeval *tv);

#ifndef INET6_ADDRSTRLEN
#define INET6_ADDRSTRLEN    46
#endif

#endif /* !__IPERF3_H */
