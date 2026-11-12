/*
 * PANIC: the "Acesso e Sessao" box, the AMF and the SMF in one process.
 *
 * One YAML with the sections global, amf and smf (notes/adr/0003): one SBI
 * server, one NRF client and one metrics server, all under amf. Only the AMF
 * registers in the NRF; the SMF is a local instance (notes/adr/0002). The
 * parts talk over HTTP/2 on lo (technique T1) or, with box.sbi_in_process,
 * without it (technique T2, notes/adr/0004).
 */

#include "ogs-sctp.h"
#include "ogs-app.h"
#include "ogs-dbi.h"
#include "ogs-metrics.h"

/*
 * The AMF's and the SMF's own headers. They clash only in the three UDM_SDM_*
 * macros, which the box does not use (notes/core/revisao-codigo.md item 12).
 */
#include "../amf/context.h"
#include "../amf/persistence.h"
#include "../amf/part.h"
#undef UDM_SDM_SUBSCRIBED
#undef UDM_SDM_CLEAR
#undef UDM_SDM_STORE
#include "../smf/context.h"
#include "../smf/persistence.h"
#include "../smf/pdu-info.h"
#include "../smf/part.h"
#undef UDM_SDM_SUBSCRIBED
#undef UDM_SDM_CLEAR
#undef UDM_SDM_STORE

/* Last: each NF's context.h sets OGS_LOG_DOMAIN to its own, box.h to the box's */
#include "box.h"

/*
 * The private event ranges must not overlap; box_start() checks it again. The
 * casts: they are members of two enums, which -Werror=enum-compare rejects.
 */
OGS_STATIC_ASSERT((int)MAX_NUM_OF_AMF_EVENT <= (int)SMF_EVT_BASE);

static const box_part_t parts[] = {
    { OpenAPI_nf_type_AMF, NULL, AMF_EVENT_BASE, MAX_NUM_OF_AMF_EVENT,
      amf_state_initial, amf_state_final },
    { OpenAPI_nf_type_SMF, "/nsmf-", SMF_EVT_BASE, SMF_EVT_TOP,
      smf_state_initial, smf_state_final },
};

static int initialized = 0;

static bool uses_db(void)
{
    return amf_self()->persistence.enabled || smf_self()->persistence.enabled;
}

/* box.sbi_in_process: technique T2 instead of T1 (notes/adr/0004) */
static bool sbi_in_process(void)
{
    yaml_document_t *document = ogs_app()->document;
    ogs_yaml_iter_t root_iter, box_iter;
    bool enabled = false;

    ogs_assert(document);

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if (strcmp(root_key, "box"))
            continue;

        ogs_yaml_iter_recurse(&root_iter, &box_iter);
        while (ogs_yaml_iter_next(&box_iter)) {
            const char *box_key = ogs_yaml_iter_key(&box_iter);
            ogs_assert(box_key);
            if (!strcmp(box_key, "sbi_in_process"))
                enabled = ogs_yaml_iter_bool(&box_iter);
            else
                ogs_warn("unknown key `%s`", box_key);
        }
    }

    return enabled;
}

int app_initialize(const char *const argv[])
{
    int rv;

    ogs_log_install_domain(&__box_log_domain, "box", ogs_core()->log.level);

    ogs_sctp_init(ogs_app()->usrsctp.udp_port);

    rv = ogs_app_parse_local_conf("amf");
    if (rv != OGS_OK) return rv;

    ogs_metrics_context_init();
    amf_metrics_specs_init();
    smf_metrics_specs_init();

    ogs_sbi_context_init(OpenAPI_nf_type_AMF);

    amf_context_init();
    rv = smf_part_context_init();
    if (rv != OGS_OK) return rv;

    rv = ogs_log_config_domain(
            ogs_app()->logger.domain, ogs_app()->logger.level);
    if (rv != OGS_OK) return rv;

    rv = ogs_sbi_context_parse_config("amf", "nrf", "scp");
    if (rv != OGS_OK) return rv;

    rv = ogs_metrics_context_parse_config("amf");
    if (rv != OGS_OK) return rv;

    box_warn_ignored_keys("smf");

    /* Before its config: smf.info goes to this instance, not to self */
    smf_part_instance_add();

    rv = amf_part_config();
    if (rv != OGS_OK) return rv;

    rv = smf_part_config();
    if (rv != OGS_OK) return rv;

    if (uses_db()) {
        if (!ogs_app()->db_uri) {
            ogs_error("persistence.enabled needs db_uri");
            return OGS_ERROR;
        }
        rv = ogs_dbi_init(ogs_app()->db_uri);
        if (rv != OGS_OK) return rv;
    }

    ogs_metrics_context_open(ogs_metrics_self());

    rv = amf_part_restore();
    if (rv != OGS_OK) return rv;

    /* PANIC: persistent context. The SMF part's sessions, before the PFCP
     * association (their N4 sessions are re-created when it comes up) */
    rv = smf_persistence_restore();
    if (rv != OGS_OK) return rv;

    /* dumper /pdu-info */
    ogs_metrics_register_custom_ep(smf_dump_pdu_info, "/pdu-info");

    rv = smf_part_open();
    if (rv != OGS_OK) return rv;

    rv = amf_part_open();
    if (rv != OGS_OK) return rv;

    /* The SMF part reaches the AMF part through self, which has no client */
    ogs_sbi_client_associate(ogs_sbi_self()->nf_instance);

    /* The local SMF instance has the same address, so the same client */
    if (sbi_in_process()) {
        ogs_sbi_client_t *client =
            NF_INSTANCE_CLIENT(ogs_sbi_self()->nf_instance);
        ogs_assert(client);
        client->in_process = true;
        ogs_info("SBI between the parts: in-process");
    }

    smf_part_subscribe();

    rv = box_start(parts, OGS_ARRAY_SIZE(parts));
    if (rv != OGS_OK) return rv;

    initialized = 1;

    ogs_info("AMF+SMF box initialize...done");

    return OGS_OK;
}

void app_terminate(void)
{
    if (!initialized) return;

    /* PANIC: persistent context. Leave the database alone from here on */
    amf_persistence_stop();
    smf_persistence_stop();

    box_stop();

    smf_part_close();
    amf_part_close();

    ogs_metrics_context_close(ogs_metrics_self());

    if (uses_db())
        ogs_dbi_final();

    amf_context_final();
    smf_part_final();
    ogs_sbi_context_final();

    smf_metrics_specs_final();
    amf_metrics_specs_final();
    ogs_metrics_context_final();

    ogs_sctp_final();

    ogs_info("AMF+SMF box terminate...done");
}
