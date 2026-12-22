# C5 — feat(wifi): exibir RSSI/latência no portal cativo e exportar/importar config da placa em JSON

> Rascunho de especificação. Esta PR altera apenas documentação. Implementação, build de aplicativo, validação em dispositivo e publicação não foram executados.

## Contexto / Oportunidade
Após o PR #29 (captive DNS Wi-Fi) e v1.1.0, mostrar a força do sinal (RSSI em dBm) e permitir backup/restore da configuração da placa em JSON agiliza muito manutenção e troca de roteador.
## Critérios de Aceite
Testes unitários para validação de schema JSON e fallback quando RSSI não está disponível.

Entrega PC: incrementar versão (> v1.1.0), gerar EXE/binário release versionado com changelog.

## Limites adicionais

Não exportar senhas Wi-Fi, tokens ou chaves; não enviar nada a serviço externo. Não fazer flash nem aplicar configuração real sem teste autorizado.

## Validação da implementação futura

RSSI em dBm com estado indisponível quando não conectado; latência separada com timeout e sem confundir com força de sinal. JSON versionado com allowlist de campos não sensíveis; validar e pré-visualizar antes de aplicar, mantendo a configuração anterior em falha.

Registrar comandos, versões e PASS / FAIL / NOT RUN. Publicar artefato versionado e changelog somente quando o escopo funcional e os testes aplicáveis estiverem concluídos, pelo processo de release do projeto.
