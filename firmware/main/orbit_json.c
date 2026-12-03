#include "orbit_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

bool orbit_json_dentro(const cJSON *obj, const char *const *permitidos)
{
    for (const cJSON *c = obj->child; c; c = c->next) {
        bool achou = false;
        for (const char *const *p = permitidos; *p; p++) achou |= c->string && !strcmp(c->string, *p);
        if (!achou) return false;
    }
    return true;
}

bool orbit_json_contagem_ate(const cJSON *grupo, const char *campo, int *saida, int max)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(grupo, campo);
    if (!v) { *saida = ORBIT_AUSENTE; return true; }
    if (!cJSON_IsNumber(v)) return false;
    double d = v->valuedouble;
    if (d < 0 || d > max || d != (double)(int)d) return false;
    *saida = (int)d;
    return true;
}

bool orbit_json_contagem(const cJSON *grupo, const char *campo, int *saida)
{
    return orbit_json_contagem_ate(grupo, campo, saida, ORBIT_MAX_CONTAGEM);
}

bool orbit_horario_z(const char *s, time_t *saida) { return util_parse_iso_utc(s, saida); }

static bool horario_campo(const cJSON *obj, const char *campo, time_t *t, bool *ok)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, campo);
    *t = 0; *ok = false;
    if (!v) return true;
    if (cJSON_IsNull(v)) { *ok = true; return true; }
    if (!cJSON_IsString(v) || !util_parse_iso_utc(v->valuestring, t)) return false;
    *ok = true;
    return true;
}

void orbit_json_copiar_hora(char *dst, const cJSON *v)
{
    dst[0] = 0;
    if (cJSON_IsString(v) && v->valuestring && strlen(v->valuestring) == 5 && v->valuestring[2] == ':') {
        memcpy(dst, v->valuestring, 5);
        dst[5] = 0;
    }
}

bool orbit_json_hora_valida_ou_nula(const cJSON *v, char dst[6])
{
    dst[0] = 0;
    if (!v || cJSON_IsNull(v)) return v != NULL;
    if (!cJSON_IsString(v) || !v->valuestring || strlen(v->valuestring) != 5 || v->valuestring[2] != ':') return false;
    const char *s = v->valuestring;
    for (int i = 0; i < 5; i++) {
        if (i != 2 && (s[i] < '0' || s[i] > '9')) return false;
    }
    int hh = (s[0] - '0') * 10 + (s[1] - '0');
    int mm = (s[3] - '0') * 10 + (s[4] - '0');
    if (hh > 23 || mm > 59) return false;
    memcpy(dst, s, 5);
    dst[5] = 0;
    return true;
}

bool orbit_json_dia_valido(const cJSON *v, char dst[11])
{
    if (!cJSON_IsString(v) || !v->valuestring || strlen(v->valuestring) != 10) return false;
    const char *s = v->valuestring;
    if (s[4] != '-' || s[7] != '-') return false;
    for (int i = 0; i < 10; i++) {
        if (i != 4 && i != 7 && (s[i] < '0' || s[i] > '9')) return false;
    }
    memcpy(dst, s, 10);
    dst[10] = 0;
    return true;
}

bool orbit_json_texto_obrigatorio(const cJSON *obj, const char *campo, size_t max_bytes, char *dst, size_t n)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, campo);
    if (!cJSON_IsString(v) || !v->valuestring || strlen(v->valuestring) > max_bytes) return false;
    orbit_copiar_utf8(dst, n, v->valuestring);
    return true;
}

bool orbit_ler(const char *json, orbit_resumo_t *r)
{
    if (!json || strlen(json) > ORBIT_MAX_BYTES) return false;
    cJSON *j = cJSON_Parse(json);
    bool ok = false;
    if (!cJSON_IsObject(j)) goto fim;
    static const char *const raiz[] = {"schema", "generatedAt", "timezone", "nextAppointmentAt", "followups",
                                       "conversations", "drafts", "radar", "health", NULL};
    if (!orbit_json_dentro(j, raiz)) goto fim;
    const cJSON *schema = cJSON_GetObjectItemCaseSensitive(j, "schema");
    if (!cJSON_IsNumber(schema) || schema->valuedouble != 1) goto fim;
    const cJSON *tz = cJSON_GetObjectItemCaseSensitive(j, "timezone");
    if (!cJSON_IsString(tz) || strlen(tz->valuestring) > 40) goto fim;

    *r = (orbit_resumo_t){0};
    const cJSON *g = cJSON_GetObjectItemCaseSensitive(j, "generatedAt");
    if (!cJSON_IsString(g) || !util_parse_iso_utc(g->valuestring, &r->gerado)) goto fim;
    r->pend_hoje = r->atrasados = r->sem_resposta = r->rascunhos = ORBIT_AUSENTE;
    r->radar_critico = r->radar_atencao = r->radar_observar = ORBIT_AUSENTE;
    r->automacoes_falhas = r->envios_falhas = ORBIT_AUSENTE;
    r->espera_max_min = r->espera_ate1h = r->espera_1a4h = r->espera_mais4h = ORBIT_AUSENTE;
    if (!horario_campo(j, "nextAppointmentAt", &r->prox_compromisso, &r->prox_compromisso_ok)) goto fim;

    const cJSON *gp;
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "followups"))) {
        static const char *const p[] = {"pendingToday", "overdue", "nextTimedReturnAt", NULL};
        if (!cJSON_IsObject(gp) || !orbit_json_dentro(gp, p) || !orbit_json_contagem(gp, "pendingToday", &r->pend_hoje) ||
            !orbit_json_contagem(gp, "overdue", &r->atrasados) ||
            !horario_campo(gp, "nextTimedReturnAt", &r->prox_retorno, &r->prox_retorno_ok)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "conversations"))) {
        static const char *const p[] = {"awaitingReply", "oldestWaitingMin", "waitingUnder1h", "waiting1to4h",
                                        "waitingOver4h", NULL};
        if (!cJSON_IsObject(gp) || !orbit_json_dentro(gp, p) || !orbit_json_contagem(gp, "awaitingReply", &r->sem_resposta) ||
            !orbit_json_contagem_ate(gp, "oldestWaitingMin", &r->espera_max_min, ORBIT_MAX_ESPERA_MIN) ||
            !orbit_json_contagem(gp, "waitingUnder1h", &r->espera_ate1h) ||
            !orbit_json_contagem(gp, "waiting1to4h", &r->espera_1a4h) ||
            !orbit_json_contagem(gp, "waitingOver4h", &r->espera_mais4h)) goto fim;
        int faixas = (r->espera_ate1h != ORBIT_AUSENTE) + (r->espera_1a4h != ORBIT_AUSENTE) +
                     (r->espera_mais4h != ORBIT_AUSENTE);
        if (faixas != 0 && faixas != 3) goto fim;
        if (faixas == 3 && (r->sem_resposta == ORBIT_AUSENTE ||
                            r->espera_ate1h + r->espera_1a4h + r->espera_mais4h != r->sem_resposta)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "drafts"))) {
        static const char *const p[] = {"awaitingApproval", NULL};
        if (!cJSON_IsObject(gp) || !orbit_json_dentro(gp, p) || !orbit_json_contagem(gp, "awaitingApproval", &r->rascunhos)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "radar"))) {
        static const char *const p[] = {"critical", "warning", "watch", NULL};
        if (!cJSON_IsObject(gp) || !orbit_json_dentro(gp, p) || !orbit_json_contagem(gp, "critical", &r->radar_critico) ||
            !orbit_json_contagem(gp, "warning", &r->radar_atencao) ||
            !orbit_json_contagem(gp, "watch", &r->radar_observar)) goto fim;
    }
    if ((gp = cJSON_GetObjectItemCaseSensitive(j, "health"))) {
        static const char *const p[] = {"automationsFailed", "scheduledSendsFailed", NULL};
        if (!cJSON_IsObject(gp) || !orbit_json_dentro(gp, p) ||
            !orbit_json_contagem(gp, "automationsFailed", &r->automacoes_falhas) ||
            !orbit_json_contagem(gp, "scheduledSendsFailed", &r->envios_falhas)) goto fim;
    }
    ok = true;
fim:
    cJSON_Delete(j);
    return ok;
}

bool orbit_tarefas_ler_pagina(const char *json, orbit_tarefas_t *acc, bool *tem_mais)
{
    if (tem_mais) *tem_mais = false;
    if (!json || !acc || strlen(json) > ORBIT_MAX_TAREFAS_BYTES) return false;
    cJSON *raiz = cJSON_Parse(json);
    static const char *const raiz_v1[] = {"schema", "generatedAt", "timezone", "day", "clientTasksOpen", "items", "truncated", NULL};
    static const char *const raiz_v2[] = {"schema", "generatedAt", "timezone", "day", "total", "offset", "hasMore", "items", NULL};
    static const char *const item_v1[] = {"id", "title", "dueTime", "alarmTime", "overdue", "done", NULL};
    static const char *const item_v2[] = {"id", "title", "client", "dueTime", "alarmTime", "overdue", "done", NULL};
    bool ok = cJSON_IsObject(raiz);
    const cJSON *sch = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "schema") : NULL;
    int versao = ok && cJSON_IsNumber(sch) ? (int)sch->valuedouble : 0;
    ok = ok && (versao == 1 || versao == 2) && sch->valuedouble == versao;
    ok = ok && orbit_json_dentro(raiz, versao == 2 ? raiz_v2 : raiz_v1);
    const cJSON *itens = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "items") : NULL;
    int max_pagina = versao == 2 ? 20 : 12;
    ok = ok && cJSON_IsArray(itens) && cJSON_GetArraySize(itens) <= max_pagina;
    bool mais = false;
    int total = 0, com_cliente = 0;
    if (ok && versao == 1) {
        ok = acc->n == 0 && orbit_json_contagem(raiz, "clientTasksOpen", &com_cliente) && com_cliente != ORBIT_AUSENTE;
    } else if (ok) {
        int offset = 0;
        const cJSON *hm = cJSON_GetObjectItemCaseSensitive(raiz, "hasMore");
        ok = orbit_json_contagem(raiz, "total", &total) && total != ORBIT_AUSENTE &&
             orbit_json_contagem(raiz, "offset", &offset) && offset == acc->n &&
             cJSON_IsBool(hm) && acc->n + cJSON_GetArraySize(itens) <= ORBIT_TAREFAS_MAX;
        mais = ok && cJSON_IsTrue(hm);
    }
    int n0 = acc->n;
    if (ok) {
        const cJSON *it;
        cJSON_ArrayForEach(it, itens) {
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
            const cJSON *ti = cJSON_GetObjectItemCaseSensitive(it, "title");
            const cJSON *cl = cJSON_GetObjectItemCaseSensitive(it, "client");
            const cJSON *od = cJSON_GetObjectItemCaseSensitive(it, "overdue");
            const cJSON *dn = cJSON_GetObjectItemCaseSensitive(it, "done");
            if (!cJSON_IsObject(it) || !orbit_json_dentro(it, versao == 2 ? item_v2 : item_v1) || !cJSON_IsNumber(id) ||
                id->valuedouble < 1 || !cJSON_IsString(ti) || (cl && !cJSON_IsString(cl)) || !cJSON_IsBool(od) ||
                !cJSON_IsBool(dn)) { ok = false; break; }
            orbit_tarefa_t *t = &acc->t[acc->n++];
            memset(t, 0, sizeof *t);
            t->id = (uint32_t)id->valuedouble;
            orbit_copiar_utf8(t->titulo, sizeof t->titulo, ti->valuestring);
            if (cl) orbit_copiar_utf8(t->cliente, sizeof t->cliente, cl->valuestring);
            orbit_json_copiar_hora(t->hora, cJSON_GetObjectItemCaseSensitive(it, "dueTime"));
            orbit_json_copiar_hora(t->alarme, cJSON_GetObjectItemCaseSensitive(it, "alarmTime"));
            t->atrasada = cJSON_IsTrue(od);
            t->feita = cJSON_IsTrue(dn);
        }
    }
    cJSON_Delete(raiz);
    if (!ok) {
        acc->n = n0;
        return false;
    }
    acc->v2 = versao == 2;
    acc->total = versao == 2 ? total : acc->n;
    if (versao == 1) acc->com_cliente = com_cliente;
    if (tem_mais) *tem_mais = mais;
    return true;
}

bool orbit_tarefas_ler(const char *json, orbit_tarefas_t *saida)
{
    if (!saida) return false;
    memset(saida, 0, sizeof *saida);
    return orbit_tarefas_ler_pagina(json, saida, NULL);
}

bool orbit_agenda_ler(const char *json, orbit_agenda_t *saida)
{
    if (!json || !saida || strlen(json) > ORBIT_MAX_AGENDA_BYTES) return false;
    orbit_agenda_t *ag = orbit_agenda_novo();
    if (!ag) return false;
    cJSON *raiz = cJSON_Parse(json);
    static const char *const root_keys[] = {"schema", "generatedAt", "timezone", "day", "calendarOk", "truncated", "total", "items", NULL};
    static const char *const item_keys[] = {"kind", "id", "title", "client", "time", "allDay", "alarmTime",
                                            "on", "overdue", NULL};
    bool ok = cJSON_IsObject(raiz) && orbit_json_dentro(raiz, root_keys);
    const cJSON *sch = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "schema") : NULL;
    const cJSON *gen = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "generatedAt") : NULL;
    const cJSON *tz = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "timezone") : NULL;
    const cJSON *day = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "day") : NULL;
    const cJSON *cal_ok = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "calendarOk") : NULL;
    const cJSON *trunc = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "truncated") : NULL;
    const cJSON *itens = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "items") : NULL;
    time_t dummy = 0;
    bool v2 = cJSON_IsNumber(sch) && sch->valuedouble == 2;
    ok = ok && cJSON_IsNumber(sch) && (sch->valuedouble == 1 || v2) &&
         cJSON_IsString(gen) && util_parse_iso_utc(gen->valuestring, &dummy) &&
         cJSON_IsString(tz) && tz->valuestring[0] &&
         orbit_json_dia_valido(day, ag->dia) &&
         cJSON_IsBool(cal_ok) && cJSON_IsBool(trunc) &&
         orbit_json_contagem(raiz, "total", &ag->total) && ag->total != ORBIT_AUSENTE &&
         cJSON_IsArray(itens) && cJSON_GetArraySize(itens) <= ORBIT_AGENDA_MAX;
    if (ok) {
        ag->calendario_ok = cJSON_IsTrue(cal_ok);
        ag->truncada = cJSON_IsTrue(trunc);
        const cJSON *it;
        cJSON_ArrayForEach(it, itens) {
            if (!cJSON_IsObject(it) || !orbit_json_dentro(it, item_keys)) { ok = false; break; }
            const cJSON *kd = cJSON_GetObjectItemCaseSensitive(it, "kind");
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
            const cJSON *ti = cJSON_GetObjectItemCaseSensitive(it, "title");
            const cJSON *cl = cJSON_GetObjectItemCaseSensitive(it, "client");
            const cJSON *tm = cJSON_GetObjectItemCaseSensitive(it, "time");
            const cJSON *ad = cJSON_GetObjectItemCaseSensitive(it, "allDay");
            const cJSON *al = cJSON_GetObjectItemCaseSensitive(it, "alarmTime");
            const cJSON *on = cJSON_GetObjectItemCaseSensitive(it, "on");
            const cJSON *od = cJSON_GetObjectItemCaseSensitive(it, "overdue");
            if (!v2 && (on || od)) { ok = false; break; }
            if (od && !cJSON_IsBool(od)) { ok = false; break; }
            if (!cJSON_IsString(kd) || !cJSON_IsString(ti) || !ti->valuestring[0] ||
                (cl && !cJSON_IsString(cl)) || !cJSON_IsBool(ad)) { ok = false; break; }
            orbit_agenda_tipo_t tipo;
            if (!strcmp(kd->valuestring, "calendar")) tipo = ORBIT_AGENDA_CALENDAR;
            else if (!strcmp(kd->valuestring, "followup")) tipo = ORBIT_AGENDA_FOLLOWUP;
            else { ok = false; break; }
            uint32_t id_tarefa = 0;
            char id_cal[98] = "";
            if (id) {
                if (tipo == ORBIT_AGENDA_FOLLOWUP) {
                    if (!cJSON_IsNumber(id) || id->valuedouble <= 0 || id->valuedouble != (double)(uint32_t)id->valuedouble) {
                        ok = false; break;
                    }
                    id_tarefa = (uint32_t)id->valuedouble;
                } else {
                    if (!cJSON_IsString(id) || !id->valuestring[0] || strlen(id->valuestring) > 96) {
                        ok = false; break;
                    }
                    snprintf(id_cal, sizeof id_cal, "%s", id->valuestring);
                }
            }
            orbit_agenda_item_t *dst = &ag->itens[ag->n++];
            memset(dst, 0, sizeof *dst);
            dst->tipo = tipo;
            dst->id_tarefa = id_tarefa;
            snprintf(dst->id_cal, sizeof dst->id_cal, "%s", id_cal);
            orbit_copiar_utf8(dst->titulo, sizeof dst->titulo, ti->valuestring);
            if (cl) orbit_copiar_utf8(dst->cliente, sizeof dst->cliente, cl->valuestring);
            if (!orbit_json_hora_valida_ou_nula(tm, dst->hora)) { ok = false; break; }
            if (al && !orbit_json_hora_valida_ou_nula(al, dst->alarme)) { ok = false; break; }
            dst->dia_todo = cJSON_IsTrue(ad);
            if (dst->dia_todo && dst->hora[0]) { ok = false; break; }
            if (on && !orbit_json_dia_valido(on, dst->em)) { ok = false; break; }
            dst->atrasado = cJSON_IsTrue(od);
            if (dst->atrasado && !dst->em[0]) { ok = false; break; }
        }
    }
    cJSON_Delete(raiz);
    if (ok) *saida = *ag;
    free(ag);
    return ok;
}

static bool ler_msg_obj(const cJSON *l, orbit_mensagem_t *m)
{
    static const char *const ult[] = {"ref", "name", "text", "waitingMin", NULL};
    if (!cJSON_IsObject(l) || !orbit_json_dentro(l, ult)) return false;
    char ref[24];
    if (!orbit_json_texto_obrigatorio(l, "ref", 16, ref, sizeof ref) || strlen(ref) != 16) return false;
    for (int i = 0; i < 16; i++)
        if (!((ref[i] >= '0' && ref[i] <= '9') || (ref[i] >= 'a' && ref[i] <= 'f'))) return false;
    memcpy(m->ref, ref, 17);
    if (!orbit_json_texto_obrigatorio(l, "name", 100, m->nome, sizeof m->nome) ||
        !orbit_json_texto_obrigatorio(l, "text", 580, m->texto, sizeof m->texto) ||
        !orbit_json_contagem_ate(l, "waitingMin", &m->espera_min, ORBIT_MAX_ESPERA_MIN) ||
        m->espera_min == ORBIT_AUSENTE) return false;
    m->tem = true;
    return true;
}

bool orbit_mensagem_ler(const char *json, orbit_mensagem_t *saida)
{
    if (!json || strlen(json) > ORBIT_MAX_MENSAGEM_BYTES) return false;
    cJSON *j = cJSON_Parse(json);
    bool ok = false;
    orbit_mensagem_t m = {0};
    if (!cJSON_IsObject(j)) goto fim;
    static const char *const raiz[] = {"schema", "generatedAt", "awaitingReply", "last", NULL};
    if (!orbit_json_dentro(j, raiz)) goto fim;
    const cJSON *sch = cJSON_GetObjectItemCaseSensitive(j, "schema");
    const cJSON *g = cJSON_GetObjectItemCaseSensitive(j, "generatedAt");
    if (!cJSON_IsNumber(sch) || sch->valuedouble != 1 || !cJSON_IsString(g) || !util_parse_iso_utc(g->valuestring, &m.gerado)) goto fim;
    if (!orbit_json_contagem(j, "awaitingReply", &m.sem_resposta) || m.sem_resposta == ORBIT_AUSENTE) goto fim;
    const cJSON *l = cJSON_GetObjectItemCaseSensitive(j, "last");
    if (!l) goto fim;
    if (!cJSON_IsNull(l) && !ler_msg_obj(l, &m)) goto fim;
    ok = true;
fim:
    cJSON_Delete(j);
    if (ok && saida) *saida = m;
    return ok;
}

bool orbit_mensagens_fila_ler(const char *json, orbit_mensagem_t *out, int max, int *out_n, int *out_sem_resposta, time_t *out_gerado)
{
    if (!json || !out || max <= 0 || strlen(json) > ORBIT_MAX_FILA_MSG_BYTES) return false;
    cJSON *j = cJSON_Parse(json);
    bool ok = false;
    int n = 0, sem_resp = 0;
    time_t gerado = 0;
    if (!cJSON_IsObject(j)) goto fim;
    static const char *const raiz[] = {"schema", "generatedAt", "awaitingReply", "items", NULL};
    if (!orbit_json_dentro(j, raiz)) goto fim;
    const cJSON *sch = cJSON_GetObjectItemCaseSensitive(j, "schema");
    const cJSON *g = cJSON_GetObjectItemCaseSensitive(j, "generatedAt");
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(j, "items");
    if (!cJSON_IsNumber(sch) || sch->valuedouble != 1 ||
        !cJSON_IsString(g) || !util_parse_iso_utc(g->valuestring, &gerado) ||
        !orbit_json_contagem(j, "awaitingReply", &sem_resp) || sem_resp == ORBIT_AUSENTE ||
        !cJSON_IsArray(items)) goto fim;
    const cJSON *it;
    cJSON_ArrayForEach(it, items) {
        if (n >= max) break;
        orbit_mensagem_t m = {0};
        m.sem_resposta = sem_resp;
        m.gerado = gerado;
        if (!ler_msg_obj(it, &m)) goto fim;
        out[n++] = m;
    }
    ok = true;
fim:
    cJSON_Delete(j);
    if (ok) {
        if (out_n) *out_n = n;
        if (out_sem_resposta) *out_sem_resposta = sem_resp;
        if (out_gerado) *out_gerado = gerado;
    }
    return ok;
}

bool orbit_revisao_ler(const char *json, orbit_revisao_t *saida)
{
    if (!json || !saida || strlen(json) > ORBIT_MAX_REVISAO_BYTES) return false;
    orbit_revisao_t *rv = orbit_revisao_novo();
    if (!rv) return false;
    cJSON *raiz = cJSON_Parse(json);
    static const char *const root_keys[] = {"schema", "generatedAt", "total", "counts", "items", "truncated", NULL};
    static const char *const cnt_keys[] = {"agenda", "opportunity", "other", NULL};
    static const char *const item_keys[] = {"source", "id", "group", "category", "label", "approveLabel",
                                            "title", "client", "detail", "confidence", "dueOn",
                                            "canApprove", "canReject", NULL};
    bool ok = cJSON_IsObject(raiz) && orbit_json_dentro(raiz, root_keys);
    const cJSON *sch = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "schema") : NULL;
    const cJSON *gen = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "generatedAt") : NULL;
    const cJSON *cnt = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "counts") : NULL;
    const cJSON *trunc = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "truncated") : NULL;
    const cJSON *itens = ok ? cJSON_GetObjectItemCaseSensitive(raiz, "items") : NULL;
    time_t dummy = 0;
    ok = ok && cJSON_IsNumber(sch) && sch->valuedouble == 1 &&
         cJSON_IsString(gen) && util_parse_iso_utc(gen->valuestring, &dummy) &&
         orbit_json_contagem(raiz, "total", &rv->total) && rv->total != ORBIT_AUSENTE &&
         cJSON_IsObject(cnt) && orbit_json_dentro(cnt, cnt_keys) &&
         orbit_json_contagem(cnt, "agenda", &rv->qtd[ORBIT_REV_AGENDA]) &&
         orbit_json_contagem(cnt, "opportunity", &rv->qtd[ORBIT_REV_OPORTUNIDADE]) &&
         orbit_json_contagem(cnt, "other", &rv->qtd[ORBIT_REV_OUTRO]) &&
         rv->qtd[0] >= 0 && rv->qtd[1] >= 0 && rv->qtd[2] >= 0 &&
         cJSON_IsBool(trunc) && cJSON_IsArray(itens) && cJSON_GetArraySize(itens) <= ORBIT_REVISAO_MAX;
    if (ok) {
        const cJSON *it;
        cJSON_ArrayForEach(it, itens) {
            if (!cJSON_IsObject(it) || !orbit_json_dentro(it, item_keys)) { ok = false; break; }
            const cJSON *src = cJSON_GetObjectItemCaseSensitive(it, "source");
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
            const cJSON *gr = cJSON_GetObjectItemCaseSensitive(it, "group");
            const cJSON *ca = cJSON_GetObjectItemCaseSensitive(it, "category");
            const cJSON *lb = cJSON_GetObjectItemCaseSensitive(it, "label");
            const cJSON *al = cJSON_GetObjectItemCaseSensitive(it, "approveLabel");
            const cJSON *ti = cJSON_GetObjectItemCaseSensitive(it, "title");
            const cJSON *cl = cJSON_GetObjectItemCaseSensitive(it, "client");
            const cJSON *dt = cJSON_GetObjectItemCaseSensitive(it, "detail");
            const cJSON *cf = cJSON_GetObjectItemCaseSensitive(it, "confidence");
            const cJSON *du = cJSON_GetObjectItemCaseSensitive(it, "dueOn");
            const cJSON *pa = cJSON_GetObjectItemCaseSensitive(it, "canApprove");
            const cJSON *pr = cJSON_GetObjectItemCaseSensitive(it, "canReject");
            if (!cJSON_IsString(src) || !src->valuestring[0] || strlen(src->valuestring) >= 20 ||
                !cJSON_IsNumber(id) || id->valuedouble <= 0 || id->valuedouble > 999999999 ||
                id->valuedouble != (double)(uint32_t)id->valuedouble ||
                !cJSON_IsString(gr) || !cJSON_IsString(lb) || (al && !cJSON_IsString(al)) ||
                !cJSON_IsString(ca) || !ca->valuestring[0] || strlen(ca->valuestring) >= 12 ||
                !cJSON_IsString(ti) || !ti->valuestring[0] ||
                (cl && !cJSON_IsString(cl)) || (dt && !cJSON_IsString(dt)) ||
                (cf && (!cJSON_IsNumber(cf) || cf->valuedouble < 0 || cf->valuedouble > 100)) ||
                !cJSON_IsBool(pa) || !cJSON_IsBool(pr)) { ok = false; break; }
            for (const char *c = src->valuestring; *c; c++) {
                if (!((*c >= 'a' && *c <= 'z') || *c == '_')) { ok = false; break; }
            }
            for (const char *c = ca->valuestring; ok && *c; c++) {
                if (!(*c >= 'a' && *c <= 'z')) ok = false;
            }
            if (!ok) break;
            orbit_rev_grupo_t g;
            if (!strcmp(gr->valuestring, "agenda")) g = ORBIT_REV_AGENDA;
            else if (!strcmp(gr->valuestring, "opportunity")) g = ORBIT_REV_OPORTUNIDADE;
            else if (!strcmp(gr->valuestring, "other")) g = ORBIT_REV_OUTRO;
            else { ok = false; break; }
            orbit_rev_item_t *d = &rv->itens[rv->n++];
            memset(d, 0, sizeof *d);
            snprintf(d->fonte, sizeof d->fonte, "%s", src->valuestring);
            d->id = (uint32_t)id->valuedouble;
            d->grupo = g;
            snprintf(d->categoria, sizeof d->categoria, "%s", ca->valuestring);
            orbit_copiar_utf8(d->rotulo, sizeof d->rotulo, lb->valuestring);
            if (al) orbit_copiar_utf8(d->rotulo_aprovar, sizeof d->rotulo_aprovar, al->valuestring);
            orbit_copiar_utf8(d->titulo, sizeof d->titulo, ti->valuestring);
            if (cl) orbit_copiar_utf8(d->cliente, sizeof d->cliente, cl->valuestring);
            if (dt) orbit_copiar_utf8(d->detalhe, sizeof d->detalhe, dt->valuestring);
            if (du && !orbit_json_dia_valido(du, d->prazo)) { ok = false; break; }
            d->confianca = cf ? (int)cf->valuedouble : -1;
            d->pode_aprovar = cJSON_IsTrue(pa);
            d->pode_rejeitar = cJSON_IsTrue(pr);
        }
    }
    cJSON_Delete(raiz);
    if (ok) *saida = *rv;
    free(rv);
    return ok;
}
