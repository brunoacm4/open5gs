/*
 * PANIC: static peers instead of the NRF (notes/adr/0007, notes/adr/0008).
 *
 *   global:
 *     parameter:
 *       no_nrf: true
 *   <nf>:
 *     sbi:
 *       client:
 *         peers:
 *           - type: UDM
 *             uri: http://10.100.1.12:7777
 *
 * Each entry becomes a local NF instance with the services and versions that
 * Open5GS's own NF of that type registers (the table below). A requester looks
 * in its local list before it asks the NRF (lib/sbi/path.c), so it finds the
 * peer without discovery.
 */

#include "ogs-sbi.h"

#define MAX_NUM_OF_PEER_SERVICE 4

typedef struct peer_type_s {
    OpenAPI_nf_type_e nf_type;
    struct {
        OpenAPI_service_name_e name;
        const char *version;        /* as in the URI */
        const char *full_version;
    } service[MAX_NUM_OF_PEER_SERVICE];   /* the unused ones have name 0 */
} peer_type_t;

/*
 * What each NF registers in its *_sbi_open() (src/<nf>/sbi-path.c). An L0 rule
 * of the lab compares the two (lab/tests/test_l0_rules.py).
 */
static const peer_type_t peer_types[] = {
    { OpenAPI_nf_type_AMF, {
        { OpenAPI_service_name_namf_comm, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 } } },
    { OpenAPI_nf_type_SMF, {
        { OpenAPI_service_name_nsmf_pdusession,
            OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 } } },
    { OpenAPI_nf_type_AUSF, {
        { OpenAPI_service_name_nausf_auth, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 } } },
    { OpenAPI_nf_type_UDM, {
        { OpenAPI_service_name_nudm_ueau, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 },
        { OpenAPI_service_name_nudm_uecm, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 },
        { OpenAPI_service_name_nudm_sdm, OGS_SBI_API_V2, OGS_SBI_API_V2_0_0 } } },
    { OpenAPI_nf_type_UDR, {
        { OpenAPI_service_name_nudr_dr, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 } } },
    { OpenAPI_nf_type_PCF, {
        { OpenAPI_service_name_npcf_am_policy_control,
            OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 },
        { OpenAPI_service_name_npcf_smpolicycontrol,
            OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 },
        { OpenAPI_service_name_npcf_policyauthorization,
            OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 } } },
    { OpenAPI_nf_type_NSSF, {
        { OpenAPI_service_name_nnssf_nsselection,
            OGS_SBI_API_V2, OGS_SBI_API_V2_0_0 } } },
    { OpenAPI_nf_type_BSF, {
        { OpenAPI_service_name_nbsf_management,
            OGS_SBI_API_V1, OGS_SBI_API_V1_0_0 } } },
};

static const peer_type_t *peer_type_find(OpenAPI_nf_type_e nf_type)
{
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(peer_types); i++) {
        if (peer_types[i].nf_type == nf_type)
            return &peer_types[i];
    }

    return NULL;
}

static int peer_add(const char *type, const char *uri)
{
    const peer_type_t *peer_type = NULL;
    OpenAPI_nf_type_e nf_type = OpenAPI_nf_type_NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    uint16_t port = 0;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];
    int i, rv;

    if (!type || !uri) {
        ogs_error("A peer needs a type and a uri");
        return OGS_ERROR;
    }

    nf_type = OpenAPI_nf_type_FromString((char *)type);
    peer_type = peer_type_find(nf_type);
    if (!peer_type) {
        ogs_error("Unknown peer type `%s`", type);
        return OGS_ERROR;
    }

    if (ogs_sbi_getaddr_from_uri(
                &scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) ==
            false) {
        ogs_error("Invalid peer uri `%s`", uri);
        return OGS_ERROR;
    }

    if (fqdn && fqdn_port &&
            fqdn_port != ogs_sbi_default_client_port(scheme)) {
        /* A service carries a port only with an address (nf_service_t) */
        ogs_error("A peer named by FQDN needs the default port [%s]", uri);
        ogs_free(fqdn);
        return OGS_ERROR;
    }

    /* No port in the uri: the scheme's default, as for any client */
    if (addr && !OGS_PORT(addr))
        port = ogs_sbi_default_client_port(scheme);
    else if (addr)
        port = OGS_PORT(addr);
    else if (addr6 && !OGS_PORT(addr6))
        port = ogs_sbi_default_client_port(scheme);
    else if (addr6)
        port = OGS_PORT(addr6);
    if (addr) addr->ogs_sin_port = htobe16(port);
    if (addr6) addr6->ogs_sin_port = htobe16(port);

    nf_instance = ogs_sbi_nf_instance_add();
    ogs_assert(nf_instance);

    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    ogs_sbi_nf_instance_set_id(nf_instance, id);
    ogs_sbi_nf_instance_set_type(nf_instance, nf_type);

    nf_instance->fqdn = fqdn;
    if (addr) {
        nf_instance->ipv4[0] = addr;
        nf_instance->num_of_ipv4 = 1;
    }
    if (addr6) {
        nf_instance->ipv6[0] = addr6;
        nf_instance->num_of_ipv6 = 1;
    }

    for (i = 0; i < MAX_NUM_OF_PEER_SERVICE &&
            peer_type->service[i].name; i++) {
        ogs_sbi_nf_service_t *nf_service = NULL;

        ogs_uuid_get(&uuid);
        ogs_uuid_format(id, &uuid);
        nf_service = ogs_sbi_nf_service_add(
                nf_instance, id, peer_type->service[i].name, scheme);
        ogs_assert(nf_service);
        ogs_sbi_nf_service_add_version(nf_service,
                peer_type->service[i].version,
                peer_type->service[i].full_version, NULL);

        /* A service needs its own endpoint to get a client */
        if (fqdn) {
            nf_service->fqdn = ogs_strdup(fqdn);
            ogs_assert(nf_service->fqdn);
        } else {
            if (addr) {
                rv = ogs_copyaddrinfo(&nf_service->addr[0].ipv4, addr);
                ogs_assert(rv == OGS_OK);
            }
            if (addr6) {
                rv = ogs_copyaddrinfo(&nf_service->addr[0].ipv6, addr6);
                ogs_assert(rv == OGS_OK);
            }
            nf_service->addr[0].is_port = true;
            nf_service->addr[0].port = port;
            nf_service->num_of_addr = 1;
        }
    }

    ogs_sbi_nf_fsm_init(nf_instance);
    ogs_sbi_client_associate(nf_instance);

    ogs_info("[%s] Static peer [%s] at %s", type, nf_instance->id, uri);

    return OGS_OK;
}

int ogs_sbi_context_parse_peers_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t peer_array, peer_iter;

    ogs_assert(parent);

    ogs_yaml_iter_recurse(parent, &peer_array);
    do {
        const char *type = NULL, *uri = NULL;
        int rv;

        if (ogs_yaml_iter_type(&peer_array) == YAML_MAPPING_NODE) {
            memcpy(&peer_iter, &peer_array, sizeof(ogs_yaml_iter_t));
        } else if (ogs_yaml_iter_type(&peer_array) == YAML_SEQUENCE_NODE) {
            if (!ogs_yaml_iter_next(&peer_array))
                break;
            ogs_yaml_iter_recurse(&peer_array, &peer_iter);
        } else if (ogs_yaml_iter_type(&peer_array) == YAML_SCALAR_NODE) {
            break;
        } else
            ogs_assert_if_reached();

        while (ogs_yaml_iter_next(&peer_iter)) {
            const char *peer_key = ogs_yaml_iter_key(&peer_iter);
            ogs_assert(peer_key);
            if (!strcmp(peer_key, "type"))
                type = ogs_yaml_iter_value(&peer_iter);
            else if (!strcmp(peer_key, "uri"))
                uri = ogs_yaml_iter_value(&peer_iter);
            else
                ogs_warn("unknown key `%s`", peer_key);
        }

        rv = peer_add(type, uri);
        if (rv != OGS_OK)
            return rv;

    } while (ogs_yaml_iter_type(&peer_array) == YAML_SEQUENCE_NODE);

    return OGS_OK;
}
