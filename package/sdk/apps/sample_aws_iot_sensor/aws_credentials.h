/* AWS IoT endpoint, device certificate and private key: replace the placeholders with your own. */
#ifndef AWS_CREDENTIALS_H_
#define AWS_CREDENTIALS_H_

/**
 * @brief Details of the MQTT broker to connect to.
 *
 * @note Your AWS IoT Core endpoint can be found in the AWS IoT console under
 * Settings/Custom Endpoint, or using the describe-endpoint API.
 */
#define AWS_IOT_ENDPOINT    "<your-endpoint>-ats.iot.<region>.amazonaws.com"

/**
 * @brief The client certificate.
 *
 * Refer to the AWS documentation below for details regarding client
 * authentication.
 * https://docs.aws.amazon.com/iot/latest/developerguide/client-authentication.html
 *
 * @note This certificate should be PEM-encoded.
 */
#define CLIENT_CERT    "-----BEGIN CERTIFICATE-----\r\n\
...insert the PEM body of your device certificate here...\r\n\
-----END CERTIFICATE-----\r\n"

/**
 * @brief The client's private key.
 *
 * Refer to the AWS documentation below for details regarding client
 * authentication.
 * https://docs.aws.amazon.com/iot/latest/developerguide/client-authentication.html
 *
 * @note This private key should be PEM-encoded.
 */
#define CLIENT_PRIVATE_KEY    "-----BEGIN RSA PRIVATE KEY-----\r\n\
...insert the PEM body of your device private key here...\r\n\
-----END RSA PRIVATE KEY-----\r\n"

#endif /* AWS_CREDENTIALS_H_ */
