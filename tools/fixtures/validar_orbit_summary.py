#!/usr/bin/env python3
"""Valida o contrato orbit.summary v1.1 (docs/roadmap/dois-firmwares/contratos/ORBIT-SUMMARY-v1.md).

Uso:
  python tools/fixtures/validar_orbit_summary.py            # roda as fixtures (validas e invalidas)
  python tools/fixtures/validar_orbit_summary.py arq.json   # valida um arquivo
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


def main(argv):
    if len(argv) > 1:
        erros = validar(Path(argv[1]).read_text(encoding="utf-8"))
        print("OK" if not erros else "\n".join(erros))
        return 1 if erros else 0
    base = Path(__file__).parent / "orbit_summary"
    falhas = 0
    for arq in sorted(base.glob("*.json")):
        erros = validar(arq.read_text(encoding="utf-8"))
        print(("OK     " if not erros else "FALHA  ") + f"valido    {arq.name}", *erros)
        falhas += bool(erros)
    for arq in sorted((base / "invalidos").glob("*.json")):
        erros = validar(arq.read_text(encoding="utf-8"))
        print(("OK     " if erros else "FALHA  ") + f"invalido  {arq.name}  ->", erros[0] if erros else "(foi aceito!)")
        falhas += not erros
    print("\n" + ("tudo certo" if not falhas else f"{falhas} falha(s)"))
    return 1 if falhas else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
