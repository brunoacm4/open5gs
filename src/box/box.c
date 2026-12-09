/*
 * PANIC: the event loop of a box (see box.h).
 *
 * Whose event is it?
 *   - private events: by number, each part has its own range;
 *   - SBI requests: by the path of the URI;
 *   - SBI responses and client-wait timers: by the requester of the transaction;
 *   - NRF management (responses and timers): the first part;
 *   - responses and client-wait timers whose transaction is gone: nobody.
 */

#include "ogs-app.h"
#include "box.h"

int __box_log_domain;

static const box_part_t *parts;
static int num_of_parts;
static ogs_fsm_t *fsms;         /* one state machine per part, same order */

static ogs_thread_t *thread;
static ogs_timer_t *t_termination_holding;

static const box_part_t *part_of_xact(void *data)
{
    ogs_pool_id_t xact_id = OGS_POINTER_TO_UINT(data);
    ogs_sbi_xact_t *xact = NULL;
    int i;

    if (xact_id < OGS_MIN_POOL_ID || xact_id > OGS_MAX_POOL_ID)
        return &parts[0];

    xact = ogs_sbi_xact_find_by_id(xact_id);
    if (!xact) {
        /*
         * The box drops the event. The NFs only log this case, but the first
         * part may not know a later part's service, and its state machine would
         * abort on it (src/amf/amf-sm.c:707).
         */
        ogs_error("SBI transaction has already been removed [%d]", xact_id);
        return NULL;
    }

    for (i = 0; i < num_of_parts; i++) {
        if (parts[i].nf_type == xact->requester_nf_type)
            return &parts[i];
    }

    return &parts[0];
}

static const box_part_t *part_of_event(ogs_event_t *e)
{
    int i;

    switch (e->id) {
    case OGS_EVENT_SBI_SERVER:
        for (i = 0; i < num_of_parts; i++) {
            if (parts[i].uri_prefix && e->sbi.request->h.uri &&
                strncmp(e->sbi.request->h.uri, parts[i].uri_prefix,
                    strlen(parts[i].uri_prefix)) == 0)
                return &parts[i];
        }
        return &parts[0];

    case OGS_EVENT_SBI_CLIENT:
        /* On NF management responses, data is not a transaction */
        if (e->sbi.response->h.uri &&
            strstr(e->sbi.response->h.uri, "/nnrf-nfm/"))
            return &parts[0];
        return part_of_xact(e->sbi.data);

    case OGS_EVENT_SBI_TIMER:
        if (e->timer_id == OGS_TIMER_SBI_CLIENT_WAIT)
            return part_of_xact(e->sbi.data);
        return &parts[0];

    default:
        for (i = 0; i < num_of_parts; i++) {
            if (e->id > parts[i].event_base && e->id < parts[i].event_top)
                return &parts[i];
        }
    }

    ogs_fatal("No part for event [%d]", e->id);
    ogs_assert_if_reached();
    return NULL;
}

static void box_main(void *data)
{
    int i, rv;

    for (i = 0; i < num_of_parts; i++)
        ogs_fsm_init(&fsms[i], parts[i].state_initial, parts[i].state_final, 0);

    for ( ;; ) {
        ogs_pollset_poll(ogs_app()->pollset,
                ogs_timer_mgr_next(ogs_app()->timer_mgr));

        /* As in amf_main(): expire the timers before using the event queue */
        ogs_timer_mgr_expire(ogs_app()->timer_mgr);

        for ( ;; ) {
            ogs_event_t *e = NULL;
            const box_part_t *part = NULL;

            rv = ogs_queue_trypop(ogs_app()->queue, (void**)&e);
            ogs_assert(rv != OGS_ERROR);

            if (rv == OGS_DONE)
                goto done;

            if (rv == OGS_RETRY)
                break;

            ogs_assert(e);
            part = part_of_event(e);
            if (part)
                ogs_fsm_dispatch(&fsms[part - parts], e);
            else if (e->id == OGS_EVENT_SBI_CLIENT)
                ogs_sbi_response_free(e->sbi.response);
            ogs_event_free(e);
        }

        /* Technique T2: no handler is using the streams answered in-process */
        ogs_sbi_server_close_local();
    }
done:

    for (i = num_of_parts - 1; i >= 0; i--)
        ogs_fsm_fini(&fsms[i], 0);
}

/*
 * The libraries (SBI, metrics) read their keys only under the first part's
 * section. Under a later part's, the NF's own parser skips them without a word
 * (e.g. src/smf/context.c:1035-1048), so they would silently do nothing
 * (notes/core/revisao-codigo.md item 18).
 */
void box_warn_ignored_keys(const char *section)
{
    static const char *const library_keys[] = {
        "default", "sbi", "nrf", "scp", "service_name", "discovery", "metrics",
    };
    yaml_document_t *document = ogs_app()->document;
    ogs_yaml_iter_t root_iter, section_iter;
    size_t i;

    ogs_assert(section);
    ogs_assert(document);

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if (strcmp(root_key, section))
            continue;

        ogs_yaml_iter_recurse(&root_iter, &section_iter);
        while (ogs_yaml_iter_next(&section_iter)) {
            const char *key = ogs_yaml_iter_key(&section_iter);
            ogs_assert(key);
            for (i = 0; i < OGS_ARRAY_SIZE(library_keys); i++) {
                if (!strcmp(key, library_keys[i]))
                    ogs_warn("`%s.%s` is ignored in a box: set it under the "
                            "first part's section", section, key);
            }
        }
    }
}

/*
 * The value of box.<name> in the YAML, false when absent. Only
 * box_sbi_in_process(), which every box calls once, warns about unknown keys.
 */
static bool box_flag(const char *name, bool warn_unknown)
{
    static const char *const box_keys[] = {
        "sbi_in_process", "no_udm_registration",
    };
    yaml_document_t *document = ogs_app()->document;
    ogs_yaml_iter_t root_iter, box_iter;
    bool enabled = false, known;
    size_t i;

    ogs_assert(name);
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
            if (!strcmp(box_key, name))
                enabled = ogs_yaml_iter_bool(&box_iter);
            known = false;
            for (i = 0; i < OGS_ARRAY_SIZE(box_keys); i++)
                if (!strcmp(box_key, box_keys[i]))
                    known = true;
            if (!known && warn_unknown)
                ogs_warn("unknown key `%s`", box_key);
        }
    }

    return enabled;
}

bool box_sbi_in_process(void)
{
    return box_flag("sbi_in_process", true);
}

bool box_no_udm_registration(void)
{
    return box_flag("no_udm_registration", false);
}

void box_self_client(void)
{
    ogs_sbi_client_t *client = NULL;

    /* Any instance at this address, a static peer too, shares this client */
    ogs_sbi_client_associate(ogs_sbi_self()->nf_instance);

    if (box_sbi_in_process()) {
        client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nf_instance);
        ogs_assert(client);
        client->in_process = true;
        ogs_info("SBI between the parts: in-process");
    }
}

/*
 * A peer of a part's type must be the box itself, so it must share self's
 * client: then box.sbi_in_process keeps its requests in the process. A peer at
 * another address, or at the box's own address under another name, would work
 * over HTTP/2 and nothing would show it (notes/adr/0009, decision 2).
 */
static bool peers_are_the_box(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_service_t *nf_service = NULL;
    void *client = NF_INSTANCE_CLIENT(self);
    bool ok = true;
    int i;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (nf_instance == self) continue;

        for (i = 0; i < num_of_parts; i++)
            if (nf_instance->nf_type == parts[i].nf_type) break;
        if (i == num_of_parts) continue;

        if (!client || NF_INSTANCE_CLIENT(nf_instance) != client) {
            ogs_error("[%s] Peer [%s] is not the box itself",
                    OpenAPI_nf_type_ToString(nf_instance->nf_type),
                    nf_instance->id);
            ok = false;
            continue;
        }
        ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
            if (nf_service->client != client) {
                ogs_error("[%s] Peer [%s]: service [%s] is not the box itself",
                        OpenAPI_nf_type_ToString(nf_instance->nf_type),
                        nf_instance->id,
                        OpenAPI_service_name_ToString(nf_service->name));
                ok = false;
            }
        }
    }

    return ok;
}

int box_start(const box_part_t *table, int num)
{
    int i;

    ogs_assert(table);
    ogs_assert(num > 0);

    parts = table;
    num_of_parts = num;

    if (!peers_are_the_box()) return OGS_ERROR;

    /* The ranges are the only thing that tells private events apart */
    for (i = 1; i < num_of_parts; i++)
        ogs_assert(parts[i - 1].event_top <= parts[i].event_base);

    fsms = ogs_calloc(num_of_parts, sizeof(*fsms));
    ogs_assert(fsms);

    thread = ogs_thread_create(box_main, NULL);
    if (!thread) return OGS_ERROR;

    return OGS_OK;
}

void box_stop(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    /* Sending NF Instance De-registration to NRF */
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
        ogs_sbi_nf_fsm_fini(nf_instance);

    /* Gracefully shutdown the server by sending GOAWAY to each session. */
    ogs_sbi_server_graceful_shutdown_all();

    /* Starting holding timer */
    t_termination_holding = ogs_timer_add(ogs_app()->timer_mgr, NULL, NULL);
    ogs_assert(t_termination_holding);
    ogs_timer_start(t_termination_holding, ogs_time_from_msec(300));

    /* Sending termination event to the queue */
    ogs_queue_term(ogs_app()->queue);
    ogs_pollset_notify(ogs_app()->pollset);

    ogs_thread_destroy(thread);
    ogs_timer_delete(t_termination_holding);

    ogs_free(fsms);
    fsms = NULL;
}
