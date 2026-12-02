"""Copia o código de pareamento direto para a área de transferência."""
import json
import subprocess
import sys
import time

from harness import open_serial, send_command
from mqtt_set import resposta


def main():
    nome_porta = sys.argv[1] if len(sys.argv) > 1 else "COM7"
    prefixo = b"OK mqtt pair "
    with open_serial(nome_porta, 0.25) as porta:
        time.sleep(5)
        send_command(porta, "!h mqtt pair")
        linha = resposta(porta, prefixo, 5)
    if not linha:
        sys.exit("A placa não devolveu um código de pareamento.")
    codigo = linha[len(prefixo):].strip()
    dados = json.loads(codigo)
    if (not isinstance(dados, dict) or dados.get("t") != "sm-mqtt"
        or dados.get("v") != 1
        or not all(isinstance(dados.get(k), str) and dados[k] for k in ("uri", "sala", "k"))):
        sys.exit("O código recebido não é compatível com o pareamento MQTT.")
    subprocess.run(
        ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
         "[Console]::InputEncoding=[Text.UTF8Encoding]::new($false); "
         "$ErrorActionPreference='Stop'; Set-Clipboard -Value ([Console]::In.ReadToEnd())"],
        input=codigo, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True,
    )
    print("Código copiado. Cole no Lumen e limpe a área de transferência após o uso.")


if __name__ == "__main__":
    try:
        main()
    except Exception:
        sys.exit("Falha ao copiar o código de pareamento.")
