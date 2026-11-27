Trabalhe no repositório `C:\Users\notefael\projetos\coucou` (Lumen para Windows, Tauri 2 + Rust + TypeScript), branch `main`. O proprietário pediu em 27/11/2026 uma release nova do Lumen para Windows: **0.7.31**.

Antes de começar, leia `AGENTS.md` (seção "Git e releases") e siga à risca `docs/roadmap/release-checklist.md`. Use o commit `8f295b2c` ("chore(release): prepara Lumen Windows 0.7.30") como modelo dos arquivos a mexer.

## O que entra na 0.7.31

São os commits depois da 0.7.30 (`git log --oneline 8f295b2c..HEAD`):
- `e434bc81` A placa ESP32 deixa de mostrar "zera em 0min" e porcentagem velha quando a janela de cota já zerou (Codex, Claude e Antigravity). Esse é o motivo desta release.
- `ece7a1a0` Encontra o `agy.exe` em LocalAppData e usa a maior cota entre os grupos do Antigravity.
- `ad5eab94` Coleta a cota do Claude (OAuth) e do Antigravity (`agy_plan`) para a placa.
- `625c7f34` Preserva a Sala e a URL do Relay ao reabrir os ajustes da placa.
- `5498b59f` Alimenta a cota do Claude pelo uso do plano da ilha.
- `f0dcee7e` Badge LAN/relay verde com atualização ao vivo e testes do cofre isolados.

Confira essa lista no `git log`. Se houver outro commit, inclua e avise.

## Passos

1. **Versão 0.7.31** nos mesmos lugares da 0.7.30:
   - `windows/package.json`, `windows/package-lock.json`, `windows/Cargo.toml`;
   - as entradas `coucou` e `coucou-hook` de `windows/Cargo.lock`;
   - `windows/src-tauri/tauri.conf.json`.
2. **Textos da versão**, em pt-BR, frases curtas e sem jargão:
   - seção 0.7.31 no `CHANGELOG.md`;
   - linha na tabela de versões do `README.md`;
   - entrada no What's new, em `windows/src/whats-new/lumen-whats-new.json` (o arquivo que a 0.7.30 usou).
   - Descreva o que a pessoa nota no uso, por exemplo: "o painel de uso da placa mostra o Codex zerado em vez de números antigos".
3. **Validações locais**. Pare e me relate se alguma falhar.
   - `python scripts/test-whats-new.py windows`
   - em `windows/`: `npx tsc --noEmit`, `npm test` e `npm run build`
   - em `windows/src-tauri/`: `cargo test --lib`
4. **Commit e push** para `origin` (`playertwo1/lumen`):
   - mensagem no padrão `chore(release): prepara Lumen Windows 0.7.31 [skip ci]`;
   - nunca faça push para `upstream` nem para `fork`;
   - adicione só os arquivos da release: `.impeccable/config.json` e `windows/design/personagens/codex-nova-persona/` não entram.
5. **Preflight** (passo 5 do checklist):
   - rode o workflow `Windows` (`windows.yml`) por `workflow_dispatch` no `main`;
   - baixe os artefatos e examine com o Microsoft Defender;
   - se o Defender acusar algo, pare e me avise antes de criar a tag.
6. **Tag** `windows-v0.7.31` no commit da release, com push da tag para `origin`.
   - Acompanhe o workflow da tag até terminar.
   - Confira a release e os assets: `Lumen-Windows-0.7.31-setup.exe` e `Lumen-Windows-0.7.31.msi`.
   - Confira também o `windows-latest`.
7. **Conferência final**: baixe os instaladores publicados, compare o SHA-256 com os digests do GitHub e examine com o Defender.
8. **Registro** no topo de `docs/arquivadas/releases/releases-windows.md`:
   - pedido, validações, IDs dos workflows e hashes;
   - o que fica **NOT_RUN** para o proprietário validar: instalar no PC e conferir na tela "Uso" da placa que o Codex aparece com 0% e "zera em —" enquanto a janela estiver zerada.
   - Pendências também em `docs/STATE-FORK.md`.
   - Commite esse registro com `[skip ci]`.

## Regras

- Não instale nada no PC do proprietário. Ele mesmo instala o `setup.exe` publicado.
- Não compre nem configure certificado de assinatura. Os instaladores saem sem Authenticode, como nas releases anteriores.
- Não grave tokens, chaves do relay, caminhos pessoais ou prompts nos docs nem nos commits.
- Nada de `--force`, `--no-verify` ou reescrever histórico. Se um push for recusado, faça `git fetch`, `git rebase origin/main` e tente de novo uma vez.

## Relato final

Responda em pt-BR, em até 10 linhas:
- versão e hash do commit;
- link da release;
- resultado de cada validação;
- hashes SHA-256 dos dois instaladores;
- o que ficou NOT_RUN.
