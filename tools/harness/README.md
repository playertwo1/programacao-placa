# Harness USB da placa

Com o build de teste gravado, instale `pyserial` no Python usado pelo harness e deixe a COM7 livre.

- `python tools/harness/harness.py --port COM7 ping` confere a comunicação.
- `python tools/harness/mqtt_set.py COM7` pede a URI, o usuário e a senha no terminal. A senha é digitada pelo responsável, sem eco.
- `python tools/harness/pair_clip.py COM7` copia o código diretamente para a área de transferência do Windows. Cole no campo de pareamento do Lumen e limpe a área de transferência depois.

Os dois utilitários aguardam cinco segundos após abrir a porta. Use apenas um utilitário ou monitor serial por vez.
