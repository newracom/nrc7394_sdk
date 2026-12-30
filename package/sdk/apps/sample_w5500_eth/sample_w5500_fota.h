#ifndef __SAMPLE_W5500_FOTA_H__
#define __SAMPLE_W5500_FOTA_H__

/* Use a numeric IPv4 address so the app can verify the W5500 route. */
#ifndef W5500_FOTA_SERVER_URL
#define W5500_FOTA_SERVER_URL "http://192.168.200.3:8080/"
#endif

#ifndef W5500_FOTA_MANIFEST_NAME
#define W5500_FOTA_MANIFEST_NAME "version"
#endif

void sample_w5500_fota_start(void);

#endif /* __SAMPLE_W5500_FOTA_H__ */
