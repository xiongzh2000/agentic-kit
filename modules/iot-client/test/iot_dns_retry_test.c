/* Exercise the real client implementation with only the discovery and MQTT
 * service boundaries replaced. No sockets, cloud credentials or background work. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define iot_dns_url_config retry_test_dns_url_config
#define iot_client_message_connect retry_test_mqtt_connect
#include "../src/iot_client.c"
#undef iot_dns_url_config
#undef iot_client_message_connect

enum discovery_result { DISCOVERY_FAILED, DISCOVERY_EMPTY, DISCOVERY_READY };
static enum discovery_result discovery_script[4];
static int discovery_count, mqtt_count, mqtt_result, bad_request;
static const char broker[] = "broker.test.invalid:8883";

#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAIL %s:%d: %s\n", __func__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)

int retry_test_dns_url_config(const pal_t *pal,
                             const iot_dns_url_config_request_t *request,
                             iot_dns_url_config_response_t *response)
{
    int index = discovery_count++;
    if (index >= 4) return OPRT_COMMUNICATION_ERROR;
    if (!request->region || strcmp(request->region, "AY") != 0 ||
        !request->env || strcmp(request->env, "pre") != 0 ||
        !request->uuid || strcmp(request->uuid, "dns_retry_device") != 0 ||
        request->config_count != 2) bad_request = 1;
    if (discovery_script[index] == DISCOVERY_FAILED) return OPRT_COMMUNICATION_ERROR;
    if (discovery_script[index] == DISCOVERY_EMPTY) return OPRT_OK;
    response->endpoints = pal->malloc(sizeof(*response->endpoints));
    if (!response->endpoints) return OPRT_MALLOC_FAILED;
    memset(response->endpoints, 0, sizeof(*response->endpoints));
    response->endpoint_count = 1;
    snprintf(response->endpoints[0].key, sizeof(response->endpoints[0].key),
             "%s", IOT_DNS_KEY_MQTTS);
    response->endpoints[0].addr = pal->malloc(sizeof(broker));
    if (!response->endpoints[0].addr) {
        pal->free(response->endpoints);
        response->endpoints = NULL;
        response->endpoint_count = 0;
        return OPRT_MALLOC_FAILED;
    }
    memcpy(response->endpoints[0].addr, broker, sizeof(broker));
    return OPRT_OK;
}

int retry_test_mqtt_connect(iot_client_t *client)
{
    mqtt_count++;
    if (!client || !client->devid[0] || !client->mqtt_url[0])
        return OPRT_INVALID_PARAMETER;
    return mqtt_result;
}

static void reset_script(void)
{
    memset(discovery_script, 0, sizeof(discovery_script));
    discovery_count = mqtt_count = bad_request = 0;
    mqtt_result = OPRT_OK;
}

static iot_client_t unresolved_client(void)
{
    iot_client_t client = {0};
    client.pal = get_default_pal();
    client.region = AY;
    client.env = PRE;
    snprintf(client.devid, sizeof(client.devid), "dns_retry_device");
    snprintf(client.secret_key, sizeof(client.secret_key), "test-secret-only");
    snprintf(client.local_key, sizeof(client.local_key), "test-local-only");
    return client;
}

static int test_failed_initial_discovery_recovers_on_later_connect(void)
{
    reset_script();
    discovery_script[0] = DISCOVERY_FAILED; /* init */
    discovery_script[1] = DISCOVERY_FAILED; /* first app retry */
    discovery_script[2] = DISCOVERY_READY;  /* next app retry */
    iot_client_config_t config = {0};
    snprintf(config.devid, sizeof(config.devid), "dns_retry_device");
    snprintf(config.secret_key, sizeof(config.secret_key), "test-secret-only");
    snprintf(config.local_key, sizeof(config.local_key), "test-local-only");
    config.region = AY;
    config.env = PRE;
    config.mqtt_disable_auto_connect = true;
    config.skip_version_report = true;
    iot_client_t *client = iot_client_init(&config);
    CHECK(client != NULL);
    CHECK(discovery_count == 1 && client->mqtt_url[0] == '\0');
    int first = iot_client_connect(client);
    int first_queries = discovery_count, first_mqtt = mqtt_count;
    int second = iot_client_connect(client);
    int second_queries = discovery_count, second_mqtt = mqtt_count;
    int valid = strcmp(client->mqtt_url, "mqtts://broker.test.invalid:8883") == 0;
    int identity_preserved = !strcmp(client->devid, config.devid) &&
        !strcmp(client->secret_key, config.secret_key) &&
        !strcmp(client->local_key, config.local_key) &&
        client->region == AY && client->env == PRE;
    iot_client_deinit(client);
    CHECK(first == OPRT_COMMUNICATION_ERROR);
    CHECK(first_queries == 2 && first_mqtt == 0);
    CHECK(second == OPRT_OK && second_queries == 3 && second_mqtt == 1);
    CHECK(valid && identity_preserved && !bad_request);
    return 0;
}

static int test_missing_endpoint_can_be_queried_again(void)
{
    reset_script();
    discovery_script[0] = DISCOVERY_EMPTY;
    discovery_script[1] = DISCOVERY_READY;
    iot_client_t client = unresolved_client();
    CHECK(iot_client_connect(&client) == OPRT_COMMUNICATION_ERROR);
    CHECK(discovery_count == 1 && mqtt_count == 0 && !client.mqtt_url[0]);
    CHECK(iot_client_connect(&client) == OPRT_OK);
    CHECK(discovery_count == 2 && mqtt_count == 1 && !bad_request);
    return 0;
}

static int test_resolved_broker_skips_discovery_and_preserves_mqtt_failure(void)
{
    reset_script();
    iot_client_t client = unresolved_client();
    snprintf(client.mqtt_url, sizeof(client.mqtt_url), "mqtts://broker.test.invalid:8883");
    mqtt_result = OPRT_TLS_HANDSHAKE_FAILED;
    CHECK(iot_client_connect(&client) == OPRT_TLS_HANDSHAKE_FAILED);
    CHECK(discovery_count == 0 && mqtt_count == 1);
    mqtt_result = OPRT_OK;
    CHECK(iot_client_connect(&client) == OPRT_OK);
    CHECK(discovery_count == 0 && mqtt_count == 2);
    return 0;
}

static int test_invalid_identity_does_not_query_discovery(void)
{
    reset_script();
    CHECK(iot_client_connect(NULL) == OPRT_INVALID_PARAMETER);
    iot_client_t client = unresolved_client();
    client.devid[0] = '\0';
    CHECK(iot_client_connect(&client) == OPRT_INVALID_PARAMETER);
    CHECK(discovery_count == 0);
    return 0;
}

int main(void)
{
    if (iot_init_default() != OPRT_OK) return 1;
    int failed = 0;
    failed += test_failed_initial_discovery_recovers_on_later_connect();
    failed += test_missing_endpoint_can_be_queried_again();
    failed += test_resolved_broker_skips_discovery_and_preserves_mqtt_failure();
    failed += test_invalid_identity_does_not_query_discovery();
    printf("DNS reconnect regression: %d passed, %d failed\n", 4 - failed, failed);
    return failed ? 1 : 0;
}
