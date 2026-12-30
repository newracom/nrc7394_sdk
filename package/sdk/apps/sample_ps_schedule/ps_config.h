#ifndef __PS_CONFIG_H__
#define __PS_CONFIG_H__

/* collected data saved to be sent to the server.*/
#define NVS_SEND_DATA "send_data"
/* size of the collected data, and of the report header put before it */
#define SEND_DATA_SIZE 1024
#define REPORT_HEADER_SIZE 48
/* CRC of the last image that was installed. */
#define NVS_FOTA_CRC "fota_crc"
/* CRC of an image that failed the CRC check, and how many times it failed. */
#define NVS_FOTA_BAD_CRC "fota_bad_crc"
#define NVS_FOTA_BAD_CNT "fota_bad_cnt"
#endif
