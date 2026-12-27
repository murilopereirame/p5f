/* See commands.h. */
#include <stdlib.h>
#include <string.h>

#include "commands.h"
#include "engine.h"
#include "ipc.h"
#include "web.h"
#include "wg_tunnel.h"

void commands_state(cJSON *out)
{
    q_state *s = malloc(sizeof(*s));
    char wg[256];
    cJSON *list;
    int i;

    if (!s)
        return;
    engine_get(s);
    cJSON_AddNumberToObject(out, "active", s->active);
    cJSON_AddNumberToObject(out, "id", s->id);
    cJSON_AddNumberToObject(out, "install", s->install);
    cJSON_AddNumberToObject(out, "retries", s->retries);
    cJSON_AddNumberToObject(out, "expires_in", (double)s->expires_in);
    cJSON_AddNumberToObject(out, "files_done", s->prog.files_done);
    cJSON_AddNumberToObject(out, "files_total", s->prog.files_total);
    cJSON_AddNumberToObject(out, "bytes_done", (double)s->prog.bytes_done);
    cJSON_AddNumberToObject(out, "bytes_total", (double)s->prog.bytes_total);
    cJSON_AddNumberToObject(out, "preparing", s->prog.preparing);
    cJSON_AddNumberToObject(out, "prepare_done", (double)s->prog.prepare_done);
    cJSON_AddNumberToObject(out, "prepare_total", (double)s->prog.prepare_total);
    cJSON_AddStringToObject(out, "name", s->name);
    cJSON_AddStringToObject(out, "status", s->status);
    cJSON_AddNumberToObject(out, "status_kind", s->status_kind);
    list = cJSON_AddObjectToObject(out, "after");
    cJSON_AddNumberToObject(list, "action", s->after.action);
    cJSON_AddNumberToObject(list, "item", s->after.item);
    cJSON_AddStringToObject(list, "title", s->after.title_id);
    cJSON_AddStringToObject(list, "name", s->after.name);
    cJSON_AddNumberToObject(out, "after_in", s->after_in);
    cJSON_AddNumberToObject(out, "exits", s->exits);
    list = cJSON_AddArrayToObject(out, "items");
    for (i = 0; i < s->n; i++) {
        const q_item *q = &s->items[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", q->id);
        cJSON_AddNumberToObject(o, "state", q->state);
        cJSON_AddNumberToObject(o, "install", q->install);
        cJSON_AddNumberToObject(o, "size", (double)q->size);
        cJSON_AddNumberToObject(o, "done", (double)q->done);
        cJSON_AddNumberToObject(o, "total", (double)q->total);
        cJSON_AddStringToObject(o, "remote", q->remote);
        cJSON_AddStringToObject(o, "note", q->note);
        cJSON_AddItemToArray(list, o);
    }
    free(s);
    if (cfg_wg[0]) {
        cJSON_AddNumberToObject(out, "wg_up", wg_tunnel_status(wg, sizeof(wg)));
        cJSON_AddStringToObject(out, "wg", wg);
    }
    web_state(out);
}

int commands_run(const char *cmd, const cJSON *msg, cJSON *out)
{
    int id = (int)ipc_num(msg, "id");
    if (strcmp(cmd, "push") == 0)
        cJSON_AddNumberToObject(out, "ok", engine_push(ipc_str(msg, "remote"),
                                (int64_t)ipc_num(msg, "size"), ipc_num(msg, "install") != 0));
    else if (strcmp(cmd, "toggle") == 0)
        engine_toggle(id);
    else if (strcmp(cmd, "cancel") == 0)
        engine_cancel(id);
    else if (strcmp(cmd, "next") == 0)
        engine_make_next(id);
    else if (strcmp(cmd, "shift") == 0)
        cJSON_AddNumberToObject(out, "index", engine_shift(id, ipc_num(msg, "dir") < 0 ? -1 : 1));
    else if (strcmp(cmd, "clear") == 0)
        engine_clear_done();
    else if (strcmp(cmd, "pause") == 0)
        engine_pause_active();
    else if (strcmp(cmd, "after") == 0)
        cJSON_AddNumberToObject(out, "ok", engine_after((int)ipc_num(msg, "action"),
                                (int)ipc_num(msg, "item"), ipc_str(msg, "title"), ipc_str(msg, "name")));
    else if (strcmp(cmd, "status") == 0)
        engine_status((int)ipc_num(msg, "kind"), ipc_str(msg, "text"));
    else
        return -1;
    return 0;
}
