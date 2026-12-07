/*
 * PANIC: the "Subscriber and Security" box, the UDM, the AUSF and the UDR in
 * one process (notes/adr/0009).
 *
 * One YAML with the sections global, udm, ausf and udr: the SBI server and
 * client are under udm, the first part. The box runs only with no NRF and no
 * SCP (global.parameter.no_nrf, notes/adr/0007): its parts find each other as
 * static peers that point at the box's own address (sbi.client.peers, notes/
 * adr/0008), so through the box's own client; box_start() refuses a UDM, AUSF
 * or UDR peer that is not. With box.sbi_in_process that client delivers
 * in-process (technique T2, notes/adr/0004), as in the first box.
 *
 * The three NFs have no private events, so their ranges are empty: every event
 * is an SBI message or an SBI timer, and box.c routes those.
 *
 * Inside the box, self is the UDM, so the AUSF sends the UDM's instance id as
 * its own (src/ausf/nudm-build.c:48,100,155). The UDM only stores it.
 */

#include "ogs-app.h"
#include "ogs-dbi.h"

#include "../udm/context.h"
#include "../udm/sbi-path.h"
#include "../ausf/context.h"
#include "../udr/context.h"

/* Last: each NF's context.h sets OGS_LOG_DOMAIN to its own, box.h to the box's */
#include "box.h"

static const box_part_t parts[] = {
    { OpenAPI_nf_type_UDM, "/nudm-", 0, 0, udm_state_initial, udm_state_final },
    { OpenAPI_nf_type_AUSF, "/nausf-", 0, 0,
      ausf_state_initial, ausf_state_final },
    { OpenAPI_nf_type_UDR, "/nudr-", 0, 0, udr_state_initial, udr_state_final },
};

static int initialized = 0;

int app_initialize(const char *const argv[])
{
    int rv;

    ogs_log_install_domain(&__box_log_domain, "box", ogs_core()->log.level);

    rv = ogs_app_parse_local_conf("udm");
    if (rv != OGS_OK) return rv;

    ogs_sbi_context_init(OpenAPI_nf_type_UDM);

    udm_context_init();
    ausf_context_init();
    udr_context_init();

    rv = ogs_log_config_domain(
            ogs_app()->logger.domain, ogs_app()->logger.level);
    if (rv != OGS_OK) return rv;

    /* Also adds the static peers, the box itself among them */
    rv = ogs_sbi_context_parse_config("udm", "nrf", "scp");
    if (rv != OGS_OK) return rv;

    /* The NRF and SCP instances always exist; a client means one is in use */
    if (!ogs_global_conf()->parameter.no_nrf ||
        NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance) ||
        NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance)) {
        ogs_error("The UDM+AUSF+UDR box runs only with no NRF and no SCP: "
                "global.parameter.no_nrf and sbi.client.peers "
                "(notes/adr/0007, 0009)");
        return OGS_ERROR;
    }

    box_warn_ignored_keys("ausf");
    box_warn_ignored_keys("udr");

    rv = udm_context_parse_config();
    if (rv != OGS_OK) return rv;

    rv = ausf_context_parse_config();
    if (rv != OGS_OK) return rv;

    rv = udr_context_parse_config();
    if (rv != OGS_OK) return rv;

    rv = ogs_dbi_init(ogs_app()->db_uri);
    if (rv != OGS_OK) return rv;

    /*
     * The UDM's: self's profile and the SBI server, for the three parts. The
     * AUSF's and the UDR's would build self and start the server again, and
     * the rest of what they do is for the NRF, which the box has not.
     */
    rv = udm_sbi_open();
    if (rv != OGS_OK) return rv;

    box_self_client();

    rv = box_start(parts, OGS_ARRAY_SIZE(parts));
    if (rv != OGS_OK) return rv;

    initialized = 1;

    ogs_info("UDM+AUSF+UDR box initialize...done");

    return OGS_OK;
}

void app_terminate(void)
{
    if (!initialized) return;

    box_stop();

    udm_sbi_close();

    ogs_dbi_final();

    udr_context_final();
    ausf_context_final();
    udm_context_final();
    ogs_sbi_context_final();

    ogs_info("UDM+AUSF+UDR box terminate...done");
}
