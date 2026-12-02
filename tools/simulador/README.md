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

Tarefas, alarmes e memória ficam em `sim-data/` e sobrevivem entre execuções. Apague a pasta para recomeçar.

## Atalhos

| Tecla | Efeito |
|---|---|
| `D` `U` `G` `T` `L` `C` `S` | Descanso, Uso, Agentes, Tarefas, Alarmes, Agenda, Ajustes |
| `1` a `6`, `0` | Rosto: repouso, ouvindo, pensando, falando, tarefa anotada, lembrete, normal |
| `A` | Alterna 0 a 3 agentes trabalhando |
| `N` | Pedido do agente (NEEDS YOU), 4 modos |
| `H` / `R` / `P` | Histórico de agentes / ritmo do uso / notificação |
| `B` | Botão lateral (enquanto segura) |
| `F1` / `Esc` | Ajuda / sair |

O mouse faz o papel do toque: clique, arraste e deslize (gestos de navegação).

## Automação pela entrada padrão

Linhas aceitas: `tecla X`, `snap arquivo.bmp`, `esperar ms`, `sair`. Exemplo:

```powershell
"esperar 2500`nsnap capturas/descanso.bmp`ntecla U`nesperar 1500`nsnap capturas/uso.bmp`nsair" | .\build\simulador.exe
```

## O que ainda não tem dados

Uso, agentes reais, agenda e clima ficam vazios ("Sem dados"). Para ver estados com dados, use as prévias (`A`, `N`, `H`, `R`, `P`). Alimentar o Uso por conta (U3) e a agenda com fixtures é o próximo passo natural.
