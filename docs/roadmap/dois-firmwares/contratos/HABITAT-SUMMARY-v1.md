# Contrato `habitat.summary` v1 (H1)

**Estado:** proposta, implementada só do lado da placa (leitor, cache, Casa Viva) e provada com fixtures no simulador. O acesso só leitura no Agent Habitat (H1.2) ainda **não existe**: é trabalho no repositório do Habitat. Volta ao [bloco H](../H-HABITAT.md). Fixtures: [`tools/fixtures/habitat_summary/`](../../../../tools/fixtures/habitat_summary/). Leitor: `firmware/main/habitat.c`; teste: comando `habitat_teste` do simulador.

## Formato

```json
{
  "schema": 1,
  "generatedAt": "2026-12-02T17:42:00Z",
  "agents": {
    "claude":      {"working": true,  "attention": false, "lastDoneAt": "2026-12-02T17:10:00Z", "hooks": true},
    "codex":       {"working": false, "attention": true,  "lastDoneAt": null, "hooks": true},
    "antigravity": {"working": false, "attention": false, "hooks": true}
  }
}
```

| Campo | Significado |
|---|---|
| `schema` | Sempre `1`; outro valor, a placa recusa. |
| `generatedAt` | Instante da leitura, UTC com `Z`; base do "Desatualizado às HH:MM". |
| `agents.<nome>` | Só `claude`, `codex`, `antigravity`. Agente ausente = não informado. |
| `working` | Trabalho ativo **confirmado** (sessão parada não conta; D do Habitat). |
| `attention` | Há pedido de atenção pendente (NEEDS YOU). |
| `lastDoneAt` | Última conclusão, UTC com `Z`; `null` = informado, sem conclusão; ausente = não informado. |
| `hooks` | Ganchos instalados e vivos (alimenta a tela Saúde, H4). |

## Regras
1. **Só os campos da lista.** Qualquer campo a mais (projeto, sessão, prompt, caminho, texto) faz a placa recusar o payload inteiro.
2. **Ausente não é falso.** Bit ausente = "Indisponível"; nunca vira "não está trabalhando".
3. Máximo de 768 bytes.
4. **Dado velho não mexe ninguém:** passados 5 minutos (`HAB_VALIDADE_S`) ou lido do `cache-habitat` no boot, a tela mostra "Desatualizado às HH:MM" e os moradores ficam onde estavam; nunca se anima a partir de dado velho.
5. Só `GET`, credencial própria da placa, rede privada, desligado por padrão; o servidor atual do Habitat (só `127.0.0.1`, com rotas que aprovam ações) não é aberto à rede (H1.1).

## Casa Viva (H2.2)
Por morador: em casa → saindo (1,5 s) → trabalhando → comemorando (3 s) → voltando (1,5 s) → em casa. `working` leva a "saindo"; `working=false` depois de trabalhar leva a "comemorando"; `attention` acende a janela com "!". A cena é um código de 3 bits (Claude, Codex, Antigravity) com 1 para quem está fora de casa: `000` a `111`, as 8 cenas do Habitat.
