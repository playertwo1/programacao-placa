#!/usr/bin/env python3
"""Valida os contratos do Orbit para a placa: orbit.summary v1.1 (ORBIT-SUMMARY-v1.md), orbit.tasks v1/v2
(ORBIT-TASKS-v1.md) e orbit.message v1 (ORBIT-MESSAGE-v1.md), em docs/roadmap/dois-firmwares/contratos/.

Uso:
  python tools/fixtures/validar_orbit_summary.py            # roda as fixtures dos tres contratos (validas e invalidas)
  python tools/fixtures/validar_orbit_summary.py arq.json   # valida um arquivo de orbit.summary
  python tools/fixtures/validar_orbit_summary.py --tasks arq.json | --message arq.json | --send arq.json
Sai com codigo 1 se algo falhar.
"""
import json
import re
import sys
from pathlib import Path

MAX_BYTES = 1024
MAX_CONTAGEM = 9999
MAX_ESPERA_MIN = 129600  # v1.1: 90 dias
ISO_Z = re.compile(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$")
ZONA = re.compile(r"^[A-Za-z_]+(/[A-Za-z_+\-0-9]+)*$")

# grupo -> {campo: tipo}; tipo "n" = contagem, "m" = minutos (v1.1), "t" = horario ISO UTC ou null
GRUPOS = {
    "followups": {"pendingToday": "n", "overdue": "n", "nextTimedReturnAt": "t"},
    "conversations": {"awaitingReply": "n", "oldestWaitingMin": "m", "waitingUnder1h": "n", "waiting1to4h": "n", "waitingOver4h": "n"},
    "drafts": {"awaitingApproval": "n"},
    "radar": {"critical": "n", "warning": "n", "watch": "n"},
    "health": {"automationsFailed": "n", "scheduledSendsFailed": "n"},
}
RAIZ = {"schema", "generatedAt", "timezone", "nextAppointmentAt", *GRUPOS}


def contagem_ok(v, maximo=MAX_CONTAGEM):
    return isinstance(v, int) and not isinstance(v, bool) and 0 <= v <= maximo


def horario_ok(v):
    return v is None or (isinstance(v, str) and ISO_Z.match(v) is not None)


def validar(texto):
    """Devolve a lista de erros (vazia = valido)."""
    erros = []
    if len(texto.encode("utf-8")) > MAX_BYTES:
        erros.append(f"maior que {MAX_BYTES} bytes")
    try:
        j = json.loads(texto)
    except ValueError as e:
        return [f"JSON invalido: {e}"]
    if not isinstance(j, dict):
        return ["a raiz precisa ser um objeto"]
    for k in j:
        if k not in RAIZ:
            erros.append(f"campo fora da lista: {k}")
    if j.get("schema") != 1 or isinstance(j.get("schema"), bool):
        erros.append("schema precisa ser 1")
    g = j.get("generatedAt")
    if not (isinstance(g, str) and ISO_Z.match(g)):
        erros.append("generatedAt obrigatorio, ISO 8601 UTC com Z")
    z = j.get("timezone")
    if not (isinstance(z, str) and ZONA.match(z)):
        erros.append("timezone obrigatorio, nome IANA")
    if "nextAppointmentAt" in j and not horario_ok(j["nextAppointmentAt"]):
        erros.append("nextAppointmentAt: ISO UTC com Z ou null")
    for nome, campos in GRUPOS.items():
        if nome not in j:
            continue
        grupo = j[nome]
        if not isinstance(grupo, dict):
            erros.append(f"{nome}: precisa ser objeto")
            continue
        for k, v in grupo.items():
            tipo = campos.get(k)
            if tipo is None:
                erros.append(f"{nome}.{k}: campo fora da lista")
            elif tipo == "n" and not contagem_ok(v):
                erros.append(f"{nome}.{k}: contagem inteira de 0 a {MAX_CONTAGEM}")
            elif tipo == "m" and not contagem_ok(v, MAX_ESPERA_MIN):
                erros.append(f"{nome}.{k}: minutos inteiros de 0 a {MAX_ESPERA_MIN}")
            elif tipo == "t" and not horario_ok(v):
                erros.append(f"{nome}.{k}: ISO UTC com Z ou null")
    conv = j.get("conversations")
    if isinstance(conv, dict):
        faixas = [conv.get(k) for k in ("waitingUnder1h", "waiting1to4h", "waitingOver4h")]
        presentes = [f for f in faixas if f is not None]
        if presentes and len(presentes) != 3:
            erros.append("conversations: as tres faixas de espera vem juntas")
        elif len(presentes) == 3 and all(contagem_ok(f) for f in presentes) and sum(presentes) != conv.get("awaitingReply"):
            erros.append("conversations: as faixas de espera precisam somar awaitingReply")
    return erros


MAX_TASKS_BYTES = 6144
MAX_AGENDA_BYTES = 4096
MAX_MESSAGE_BYTES = 1536
HORA = re.compile(r"^([01]\d|2[0-3]):[0-5]\d$")
DIA = re.compile(r"^\d{4}-\d{2}-\d{2}$")
REF = re.compile(r"^[0-9a-f]{16}$")
ITEM_V1 = {"id", "title", "dueTime", "alarmTime", "overdue", "done"}
ITEM_V2 = ITEM_V1 | {"client"}
ITEM_AGENDA = {"kind", "id", "title", "client", "time", "allDay", "alarmTime"}


def _hora_ok(v):
    return v is None or (isinstance(v, str) and HORA.match(v) is not None)


def validar_tasks(texto):
    """orbit.tasks v1 (so tarefas sem cliente) ou v2 (todas, com cliente, paginadas)."""
    erros = []
    if len(texto.encode("utf-8")) > MAX_TASKS_BYTES:
        erros.append(f"maior que {MAX_TASKS_BYTES} bytes")
    try:
        j = json.loads(texto)
    except ValueError as e:
        return [f"JSON invalido: {e}"]
    if not isinstance(j, dict):
        return ["a raiz precisa ser um objeto"]
    v = j.get("schema")
    if v not in (1, 2) or isinstance(v, bool):
        return ["schema precisa ser 1 ou 2"]
    raiz = {"schema", "generatedAt", "timezone", "day", "items"} | ({"total", "offset", "hasMore"} if v == 2 else {"clientTasksOpen", "truncated"})
    for k in j:
        if k not in raiz:
            erros.append(f"campo fora da lista: {k}")
    if not (isinstance(j.get("generatedAt"), str) and ISO_Z.match(j["generatedAt"])):
        erros.append("generatedAt obrigatorio, ISO 8601 UTC com Z")
    itens = j.get("items")
    maximo = 20 if v == 2 else 12
    if not isinstance(itens, list) or len(itens) > maximo:
        erros.append(f"items: lista de ate {maximo}")
        itens = []
    if v == 2:
        if not contagem_ok(j.get("total")):
            erros.append("total: contagem inteira")
        if j.get("offset") != 0 or isinstance(j.get("offset"), bool):
            # a primeira pagina e a unica validada isoladamente; as seguintes continuam a lista (offset == n)
            erros.append("offset: a pagina isolada comeca em 0")
        if not isinstance(j.get("hasMore"), bool):
            erros.append("hasMore: booleano")
    elif not contagem_ok(j.get("clientTasksOpen")):
        erros.append("clientTasksOpen: contagem inteira")
    permitido = ITEM_V2 if v == 2 else ITEM_V1
    for i, it in enumerate(itens):
        if not isinstance(it, dict):
            erros.append(f"items[{i}]: precisa ser objeto")
            continue
        for k in it:
            if k not in permitido:
                erros.append(f"items[{i}].{k}: campo fora da lista")
        if not (isinstance(it.get("id"), int) and not isinstance(it.get("id"), bool) and it["id"] >= 1):
            erros.append(f"items[{i}].id: inteiro >= 1")
        if not isinstance(it.get("title"), str):
            erros.append(f"items[{i}].title: texto")
        if "client" in it and not isinstance(it["client"], str):
            erros.append(f"items[{i}].client: texto")
        for k in ("dueTime", "alarmTime"):
            if not _hora_ok(it.get(k)):
                erros.append(f"items[{i}].{k}: HH:MM ou null")
        for k in ("overdue", "done"):
            if not isinstance(it.get(k), bool):
                erros.append(f"items[{i}].{k}: booleano")
    return erros


def validar_message(texto):
    """orbit.message v1: a ultima conversa sem resposta (nome e trecho, sem telefone nem JID)."""
    erros = []
    if len(texto.encode("utf-8")) > MAX_MESSAGE_BYTES:
        erros.append(f"maior que {MAX_MESSAGE_BYTES} bytes")
    try:
        j = json.loads(texto)
    except ValueError as e:
        return [f"JSON invalido: {e}"]
    if not isinstance(j, dict):
        return ["a raiz precisa ser um objeto"]
    for k in j:
        if k not in {"schema", "generatedAt", "awaitingReply", "last"}:
            erros.append(f"campo fora da lista: {k}")
    if j.get("schema") != 1 or isinstance(j.get("schema"), bool):
        erros.append("schema precisa ser 1")
    if not (isinstance(j.get("generatedAt"), str) and ISO_Z.match(j["generatedAt"])):
        erros.append("generatedAt obrigatorio, ISO 8601 UTC com Z")
    if not contagem_ok(j.get("awaitingReply")):
        erros.append("awaitingReply: contagem inteira")
    if "last" not in j:
        erros.append("last: obrigatorio (objeto ou null)")
    elif j["last"] is not None:
        u = j["last"]
        if not isinstance(u, dict):
            return erros + ["last: objeto ou null"]
        for k in u:
            if k not in {"ref", "name", "text", "waitingMin"}:
                erros.append(f"last.{k}: campo fora da lista")
        if not (isinstance(u.get("ref"), str) and REF.match(u["ref"])):
            erros.append("last.ref: 16 caracteres hex minusculos")
        if not (isinstance(u.get("name"), str) and len(u["name"]) <= 32):
            erros.append("last.name: texto de ate 32 caracteres")
        if not (isinstance(u.get("text"), str) and len(u["text"]) <= 240):
            erros.append("last.text: texto de ate 240 caracteres")
        if not contagem_ok(u.get("waitingMin"), MAX_ESPERA_MIN):
            erros.append("last.waitingMin: minutos inteiros")
    return erros


def validar_agenda(texto):
    """orbit.agenda v1: eventos do Google Agenda e follow-ups do dia (<= 4096 B)."""
    erros = []
    if len(texto.encode("utf-8")) > MAX_AGENDA_BYTES:
        erros.append(f"maior que {MAX_AGENDA_BYTES} bytes")
    try:
        j = json.loads(texto)
    except ValueError as e:
        return [f"JSON invalido: {e}"]
    if not isinstance(j, dict):
        return ["a raiz precisa ser um objeto"]
    for k in j:
        if k not in {"schema", "generatedAt", "timezone", "day", "calendarOk", "total", "items", "truncated"}:
            erros.append(f"campo fora da lista: {k}")
    if j.get("schema") != 1 or isinstance(j.get("schema"), bool):
        erros.append("schema precisa ser 1")
    if not (isinstance(j.get("generatedAt"), str) and ISO_Z.match(j["generatedAt"])):
        erros.append("generatedAt obrigatorio, ISO 8601 UTC com Z")
    if not (isinstance(j.get("timezone"), str) and ZONA.match(j["timezone"])):
        erros.append("timezone obrigatorio, nome IANA")
    if not (isinstance(j.get("day"), str) and DIA.match(j["day"])):
        erros.append("day obrigatorio, AAAA-MM-DD")
    if not isinstance(j.get("calendarOk"), bool):
        erros.append("calendarOk: booleano")
    if not contagem_ok(j.get("total")):
        erros.append("total: contagem inteira")
    if not isinstance(j.get("truncated"), bool):
        erros.append("truncated: booleano")
    itens = j.get("items")
    if not isinstance(itens, list) or len(itens) > 20:
        erros.append("items: lista de ate 20")
        itens = []
    for i, it in enumerate(itens):
        if not isinstance(it, dict):
            erros.append(f"items[{i}]: precisa ser objeto")
            continue
        for k in it:
            if k not in ITEM_AGENDA:
                erros.append(f"items[{i}].{k}: campo fora da lista")
        if it.get("kind") not in ("calendar", "followup"):
            erros.append(f"items[{i}].kind: calendar ou followup")
        if "id" in it:
            if it.get("kind") == "followup":
                if not (isinstance(it["id"], int) and not isinstance(it["id"], bool) and it["id"] > 0):
                    erros.append(f"items[{i}].id: inteiro positivo para followup")
            elif not (isinstance(it["id"], str) and 1 <= len(it["id"]) <= 128):
                erros.append(f"items[{i}].id: string valida para calendar")
        if not (isinstance(it.get("title"), str) and it["title"]):
            erros.append(f"items[{i}].title: texto obrigatorio")
        if "client" in it and not isinstance(it["client"], str):
            erros.append(f"items[{i}].client: texto")
        if not _hora_ok(it.get("time")):
            erros.append(f"items[{i}].time: HH:MM ou null")
        if "alarmTime" in it and not _hora_ok(it["alarmTime"]):
            erros.append(f"items[{i}].alarmTime: HH:MM ou null")
        if not isinstance(it.get("allDay"), bool):
            erros.append(f"items[{i}].allDay: booleano")
        elif it["allDay"] and it.get("time") is not None:
            erros.append(f"items[{i}]: allDay true exige time null")
    return erros


def validar_send(texto):
    """Resposta de POST .../send (D74): 'sent:true' so com state 'sent'; incerto nunca vira enviado."""
    try:
        j = json.loads(texto)
    except ValueError as e:
        return [f"JSON invalido: {e}"]
    if not isinstance(j, dict):
        return ["a raiz precisa ser um objeto"]
    erros = []
    for k in j:
        if k not in {"ok", "sent", "state", "uncertain", "error", "conflict", "gone", "busy", "limit"}:
            erros.append(f"campo fora da lista: {k}")
    sent = j.get("sent")
    if not isinstance(sent, bool):
        erros.append("sent: booleano obrigatorio")
    elif sent:
        if j.get("state") != "sent" or j.get("ok") is not True or "error" in j or j.get("uncertain"):
            erros.append("sent:true exige ok:true, state 'sent' e nenhum erro nem incerteza")
    elif j.get("uncertain") is True:
        if j.get("state") != "uncertain":
            erros.append("uncertain:true exige state 'uncertain'")
    elif "error" not in j:
        erros.append("sent:false sem uncertain exige error ('Nao enviado')")
    elif j.get("state") in ("sent", "pending_approval"):
        erros.append("estado incompativel com sent:false")
    return erros


def rodar_pasta(base, validador, nome):
    falhas = 0
    for arq in sorted(base.glob("*.json")):
        erros = validador(arq.read_text(encoding="utf-8"))
        print(("OK     " if not erros else "FALHA  ") + f"valido    {nome}/{arq.name}", *erros)
        falhas += bool(erros)
    for arq in sorted((base / "invalidos").glob("*.json")):
        erros = validador(arq.read_text(encoding="utf-8"))
        print(("OK     " if erros else "FALHA  ") + f"invalido  {nome}/{arq.name}  ->", erros[0] if erros else "(foi aceito!)")
        falhas += not erros
    return falhas


def main(argv):
    if len(argv) > 2 and argv[1] in ("--tasks", "--agenda", "--message", "--send"):
        v = {"--tasks": validar_tasks, "--agenda": validar_agenda, "--message": validar_message, "--send": validar_send}[argv[1]]
        erros = v(Path(argv[2]).read_text(encoding="utf-8"))
        print("OK" if not erros else "\n".join(erros))
        return 1 if erros else 0
    if len(argv) > 1:
        erros = validar(Path(argv[1]).read_text(encoding="utf-8"))
        print("OK" if not erros else "\n".join(erros))
        return 1 if erros else 0
    raiz = Path(__file__).parent
    falhas = rodar_pasta(raiz / "orbit_summary", validar, "orbit_summary")
    falhas += rodar_pasta(raiz / "orbit_tasks", validar_tasks, "orbit_tasks")
    falhas += rodar_pasta(raiz / "orbit_agenda", validar_agenda, "orbit_agenda")
    falhas += rodar_pasta(raiz / "orbit_message", validar_message, "orbit_message")
    falhas += rodar_pasta(raiz / "orbit_send", validar_send, "orbit_send")
    print("\n" + ("tudo certo" if not falhas else f"{falhas} falha(s)"))
    return 1 if falhas else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
