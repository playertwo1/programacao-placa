# Simulador do firmware (SDL)

Roda as **telas e a lógica reais** do firmware (`main.c`, `hub.c`, `nav.c`, `tasks_ui.c`, `alarms.c`, `agenda_ui.c`, `settings_ui.c`, `descanso_eco.c`, `historico_agentes.c`, o Bento) numa janela 480×480 no PC. Nada de hardware: ESP-IDF, FreeRTOS, NVS, rede, MQTT, áudio, IA, cartão SD e bateria são substituídos por versões de mesa em `src/` e `compat/`.

Não valida toque real, desenho na tela AMOLED, memória, Wi-Fi nem áudio. Serve para ver layout, navegação e estados antes de gravar na placa.

## Instalar (Windows, uma vez)

1. MSYS2: `winget install MSYS2.MSYS2`
2. No terminal MSYS2 UCRT64: `pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,SDL2,pkgconf}`

## Compilar e rodar

No PowerShell, a partir de `tools/simulador`:

```powershell
.\compilar.ps1
.\executar.ps1
```

Para simular o alvo `trabalho` do firmware (sem voz, tela Trabalho de início; build em `build-trabalho\`):

```powershell
.\compilar.ps1 -Produto trabalho
.\executar.ps1 -Produto trabalho
```

Tarefas, alarmes e memória ficam em `sim-data/` e sobrevivem entre execuções. Apague a pasta para recomeçar.

## Atalhos

| Tecla | Efeito |
|---|---|
| `D` `U` `G` `T` `L` `C` `S` | Descanso, Uso, Agentes, Tarefas, Alarmes, Agenda, Ajustes |
| `1` a `6`, `0` | Rosto: repouso, ouvindo, pensando, falando, tarefa anotada, lembrete, normal |
| `W` / `O` | Abre a tela Trabalho (Orbit) / troca a fixture do resumo (completo v1, com espera v1.1, dia vazio, espera zero, parcial, com falhas, nunca recebeu) |
| `A` | Alterna 0 a 3 agentes trabalhando |
| `N` | Pedido do agente (NEEDS YOU), 4 modos |
| `H` / `R` / `P` | Histórico de agentes / ritmo do uso / notificação |
| `B` | Botão lateral (enquanto segura) |
| `F1` / `Esc` | Ajuda / sair |

O mouse faz o papel do toque: clique, arraste e deslize (gestos de navegação).

## Automação pela entrada padrão

Linhas aceitas: `tecla X`, `snap arquivo.bmp`, `esperar ms`, `orbit_teste` (confere o leitor em C contra as fixtures do contrato), `sair`. Exemplo:

```powershell
"esperar 2500`nsnap capturas/descanso.bmp`ntecla U`nesperar 1500`nsnap capturas/uso.bmp`nsair" | .\build\simulador.exe
```

## Dados de teste (PC de mentira)

`src/sim_fixtures.c` responde no lugar do Lumen e do Worker pelo mesmo caminho HTTP que o hub do firmware usa, então Uso, Agentes e a linha de agenda do Descanso vêm do código real:

- **Uso:** Claude, Codex e Antigravity com 5 h e semana, o modelo mais pesado do Claude (Opus) e o ritmo (acaba antes do reset / chega a 58% no reset). As porcentagens de 5 h sobem devagar com o relógio.
- **Agentes:** 2 do Claude, 2 do Codex (um esperando) e 1 do Antigravity.
- **Histórico de 20 semanas** do uso e **agenda** do hub (4 compromissos de hoje).
- **Tela Agenda:** 8 compromissos de hoje e dos próximos dias, gravados em `sim-data/agenda.json` a cada abertura, relativos à data atual.

`K` desliga o PC de mentira: o Uso passa a "Sem conexão" e dá para conferir os estados de dado ausente e antigo.

Ainda sem dados: o histórico de turnos da tela Agentes (vem só por MQTT), clima real, MQTT e o pedido do agente (use `N`). Para mudar os valores, edite `src/sim_fixtures.c`.
