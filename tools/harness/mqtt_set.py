"""Configura o broker pela USB com senha digitada no terminal, sem eco."""
import getpass
import re
import sys
import time
import warnings

from harness import open_serial, send_command


def resposta(porta, prefixo, segundos):
    prazo = time.monotonic() + segundos
    while time.monotonic() < prazo:
        linha = porta.readline()
        if linha.startswith(prefixo):
            return linha
        if linha.startswith((b"ERR ", b"FAIL ")):
            return b""
    return b""


def main():
    if not sys.stdin.isatty():
        sys.exit("Abra este comando em um terminal interativo.")
    nome_porta = sys.argv[1] if len(sys.argv) > 1 else "COM7"
    uri = input("URI do broker (mqtts://servidor:8883): ").strip()
    usuario = input("Usuário MQTT: ").strip()
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        senha = getpass.getpass("Senha MQTT: ")
    campos = ((uri, 127), (usuario, 63), (senha, 95))
    if not uri.startswith("mqtts://") or any(
        not valor or len(valor.encode("utf-8")) > limite
        or any(c.isspace() or ord(c) < 32 or ord(c) == 127 for c in valor)
        for valor, limite in campos
    ):
        sys.exit("URI ou credenciais incompatíveis com o comando do firmware.")
    with open_serial(nome_porta, 0.25) as porta:
        time.sleep(5)
        send_command(porta, f"!h mqtt set {uri} {usuario} {senha}")
        if not resposta(porta, b"OK mqtt set ", 5):
            sys.exit("A placa não confirmou a configuração MQTT.")
        for _ in range(15):
            time.sleep(3)
            send_command(porta, "!h mqtt")
            estado = resposta(porta, b"OK mqtt ", 3)
            if re.search(rb"\bconnected=1\b", estado):
                print("Broker conectado.")
                return
    sys.exit("A configuração foi recebida, mas o broker não conectou no prazo.")


if __name__ == "__main__":
    try:
        main()
    except Exception:
        sys.exit("Falha ao configurar pelo terminal ou pela porta serial.")
