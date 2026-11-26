"""Leva o login da placa (auth.json) para firmware/sdkconfig e apaga o auth.json.

Depois disso, só a placa usa esse login: o token de renovação pode mudar a cada uso,
e se o PC renovasse também, um derrubaria o outro.

Uso:  python tools/chatgpt_oauth/provisionar.py
Depois: compilar e gravar o firmware (idf.py -p COM7 flash monitor).
Para um login novo: rode login.py e este script de novo.
"""
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
AUTH_FILE = pathlib.Path(__file__).with_name("auth.json")
SDKCONFIG = ROOT / "firmware" / "sdkconfig"


def set_option(text: str, name: str, value: str) -> str:
    line = f'CONFIG_{name}="{value}"'
    pattern = re.compile(rf"^(# )?CONFIG_{name}(=.*| is not set)$", re.M)
    if pattern.search(text):
        return pattern.sub(lambda _: line, text, count=1)
    return text.rstrip("\n") + "\n" + line + "\n"


def main() -> int:
    if not AUTH_FILE.exists():
        print("Sem auth.json: rode antes python tools/chatgpt_oauth/login.py")
        return 1
    if not SDKCONFIG.exists():
        print(f"Sem {SDKCONFIG}: rode antes idf.py set-target esp32s3 em firmware/")
        return 1
    auth = json.loads(AUTH_FILE.read_text())
    if not auth.get("refresh_token") or not auth.get("account_id"):
        print("auth.json sem token de renovação ou conta: faça o login de novo.")
        return 1
    text = SDKCONFIG.read_text()
    text = set_option(text, "CHATGPT_REFRESH_TOKEN", auth["refresh_token"])
    text = set_option(text, "CHATGPT_ACCOUNT_ID", auth["account_id"])
    SDKCONFIG.write_text(text)
    AUTH_FILE.unlink()
    print("Token gravado em firmware/sdkconfig (fora do git) e auth.json apagado.")
    print("Agora compile e grave: idf.py -p COM7 flash monitor")
    return 0


if __name__ == "__main__":
    sys.exit(main())
