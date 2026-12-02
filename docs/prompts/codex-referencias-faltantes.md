# Prompt para o Codex: referências visuais que faltam

Cole o bloco abaixo no Codex, com a pasta `C:\Users\notefael\projetos\esp32-s3-amoled-2-16` aberta.

```text
Crie as imagens de referência visual que faltam para as próximas frentes da placa Waveshare ESP32-S3-Touch-AMOLED-2.16. Fale comigo em português do Brasil.

## Formato (vale para todas)
- PNG 480×480, tela QUADRADA (nunca redonda), fundo escuro AMOLED, sem moldura de aparelho.
- Texto em português do Brasil, legível a 480 px; alvos de toque com pelo menos 48 px.
- Siga o estilo já aprovado em `docs/design/referencias/` (veja `README.md`, `refinamento/README.md` e as telas `inicio-bento-chibi-*`, `uso-3-provedores-480.png`, `configuracoes-480.png`) e o personagem Bento já existente; NÃO redesenhe o personagem.
- Dado ausente aparece como "Indisponível" e dado antigo como "Desatualizado às HH:MM"; nunca mostre zero no lugar de dado ausente.
- Use só dados fictícios. Nenhum nome, telefone, valor ou cliente real.

## Entregas (salve em `docs/design/referencias/dois-firmwares/`)
1. Trabalho (Orbit): **substituído por [codex-referencias-orbit.md](codex-referencias-orbit.md)** (levantamento completo das telas do Orbit, incluindo Mensagens e Meu Dia). Itens antigos, só para registro:
   - `inicio-trabalho-480.png`: próximo compromisso, follow-ups vencidos/hoje, conversas sem resposta, rascunhos, radar em três cores e próximo alarme.
   - `inicio-trabalho-desatualizado-480.png` e `inicio-trabalho-indisponivel-480.png`.
   - `faixa-saude-trabalho-480.png`: faixa de falha de automação ou de envio agendado.
2. Programação (Agent Habitat), em `habitat/`:
   - `casa-viva-8-cenas-prancha.png` (prancha com as 8 cenas, combinações dos moradores Claude, Codex e Antigravity presentes ou ausentes) e uma PNG 480×480 por cena, `casa-viva-000-480.png` a `casa-viva-111-480.png`.
   - `casa-viva-comemorando-480.png`: morador comemora ao terminar e volta pela porta.
   - `saude-480.png`: ganchos instalados, ligação com o PC e hora da última atualização por fonte.
3. Uso por conta (U3), em `uso/`:
   - `uso-contas-resumo-480.png`: provedores com a quantidade de contas.
   - `uso-contas-lista-480.png`: 3 contas Antigravity (cotas por grupo de modelos) e 2 do Claude, com apelido, cota e renovação.
   - `uso-conta-reconectar-480.png`: só uma conta pede reconexão; as demais seguem atualizando.
4. Troca de firmware, em `troca/`:
   - `configuracoes-trocar-firmware-480.png`, `troca-confirmar-480.png`, `troca-reiniciando-480.png`, `troca-falhou-voltando-480.png`.

## Regras
- Não altere nenhuma imagem existente. Não mexa em `firmware/`.
- Crie um `README.md` na pasta nova com o índice e o que cada imagem mostra.
- Ao final, liste o que criou e diga o que ficou de fora. Não faça commit nem push.
```
