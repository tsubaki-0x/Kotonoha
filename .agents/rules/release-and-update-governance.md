---
description: Regras obrigatórias de versionamento (SemVer), atualizações imutáveis, implementação de features, correções de bugs, prevenção de regressões e manutenção a longo prazo para agentes de IA.
---

# Regras de Atualização, Implementação e Correções (Governança de Release para Agentes de IA)

Este documento define as **regras técnicas obrigatórias** que qualquer agente de IA (e contribuidor humano) deve seguir ao **implementar novas funcionalidades**, **corrigir bugs**, **atualizar pacotes/builds** ou **publicar releases** nos ports de jogos baseados em Kotonoha (School Days HQ e projetos derivados como Cross Days).

Baseado nos padrões de engenharia de software da indústria: **Semantic Versioning 2.0.0** (`semver.org`), **Keep a Changelog 1.1.0** (`keepachangelog.com`), **Conventional Commits 1.0.0** (`conventionalcommits.org`), **GitHub Immutable Releases**, **Google Engineering Practices** e práticas de portabilidade multiplataforma (Windows, Linux, macOS, Android, iOS).

---

## 1. Regras de Versionamento (`MAJOR.MINOR.PATCH`) — Quando Mudar a Versão

Toda release pública segue estritamente **SemVer 2.0.0**: `vMAJOR.MINOR.PATCH` (sem zeros à esquerda, ex.: `v1.0.1`, `v1.1.0`, `v2.0.0`; pré-releases: `v1.1.0-beta.1`, `v1.1.0-rc.1`).

### Matriz de Decisão de Versão

| Tipo de Mudança | Mudar Versão? | Novo Número (ex. após `v1.0.0`) | Exemplos Concretos no Projeto |
|---|---|---|---|
| **Somente docs/README/notas da release** (zero alteração em binários ou assets distribuídos) | **NÃO** | Mantém versão atual | Corrigir typo no `README.md`, atualizar `BUILD-AUDIT.md`, adicionar nota de instalação |
| **Correção de bug retrocompatível** (código, áudio, vídeo, UI, legendas `.ass`, tradução `.json`/`.GPK`, empacotamento, segurança) | **SIM — `PATCH`** | `v1.0.1` | Corrigir contraste de dropdown (`ImGuiCol_PopupBg`), sync de legenda OP/ED, créditos em idioma errado, crash de áudio no Linux |
| **Nova funcionalidade retrocompatível** visível ao usuário (mantendo 100% compatibilidade com saves e `Config.DAT`) | **SIM — `MINOR`** (zera `PATCH`) | `v1.1.0` | Adicionar idioma Japonês ou Polonês, desbloqueio de todos os finais/Replay, novo upscaler, suporte a nova plataforma/arquitetura |
| **Mudança incompatível (Breaking Change)** | **SIM — `MAJOR`** (zera `MINOR` e `PATCH`) | `v2.0.0` | Novo formato de save sem migração, aumento do piso mínimo de SO (`glibc`, `macOS`, `iOS`, Android `minSdk`) que abandona dispositivos antes suportados, mudança de assinatura de APK que exige desinstalação |
| **Build experimental / candidato de teste** antes da release estável | **SIM — Pré-release** | `v1.1.0-rc.1` / `v0.1.0-alpha.1` | Testar novo idioma grande, grande refactor de renderizador ou novo port em estágio sensível (ex.: Cross Days em `0.y.z`) |

### Lei da Imutabilidade de Releases (NUNCA VIOLAR)
1. **NUNCA sobrescreva binários ou ZIPs de uma tag/release já publicada** (`gh release upload --clobber` em versão já baixada por usuários é **PROIBIDO** a partir da próxima release).
2. Se **qualquer byte** de qualquer executável, biblioteca, APK, IPA ou asset distribuído (`.ass`, `.json`, `.GPK`, ícone, overlay) mudar após a publicação, **OBRIGATORIAMENTE** crie uma nova tag/versão (`PATCH` mínimo, ex.: `v1.0.1`).
3. **Exceção única:** editar apenas texto das *Release Notes* (corrigir typo ou adicionar aviso pós-release) é permitido sem alterar binários nem a tag.
4. **Fluxo Draft-First obrigatório:** crie a release no GitHub como **Draft**, suba **todos** os pacotes de todas as plataformas + `MANIFEST.json` + `SHA256SUMS.txt`, valide a integridade de todos os arquivos e só então publique atomicamente como `Latest`.

### Sincronia de Versão nas 5 Plataformas
Ao fazer bump de `vMAJOR.MINOR.PATCH`, sincronizar antes de compilar:
- **Git / GitHub Release / Nomes de pacotes:** `vMAJOR.MINOR.PATCH` (ex.: `SchoolDaysHQ-v1.0.1-Windows-x86_64-DIST.zip`).
- **Android (`build.gradle`):**
  - `versionName = "MAJOR.MINOR.PATCH"`
  - `versionCode = MAJOR * 1000000 + MINOR * 10000 + PATCH * 100 + BUILD_ITER` (estritamente crescente!).
  - **Assinatura obrigatória:** preservar sempre o mesmo `signer_sha256` para permitir upgrade direto sem perder saves.
- **macOS & iOS (`Info.plist` / `.xcconfig`):**
  - `CFBundleShortVersionString = "MAJOR.MINOR.PATCH"`
  - `CFBundleVersion` estritamente crescente (ex.: `10001` ou contador monotônico de build).
- **Windows / Linux / `MANIFEST.json`:** `port_version` e `VERSION` sincronizados com a tag exata.

---

## 2. Regras Obrigatórias para Correções de Bugs (`fix:`)

Antes de editar uma única linha para corrigir um bug, o agente DEVE executar este protocolo em ordem:

1. **Confirmar Bug vs. Comportamento Retail Original:**
   - Verificar no código e nos registros forenses se o comportamento relatado é de fato um defeito ou fidelidade intencional ao jogo original (ex.: 4:3 em fullscreen achatado e estouro da barra de Feel no *School Days HQ*). **Nunca "consertar" comportamento retail fiel sem autorização explícita do dono do projeto.**
2. **Isolar a Causa Raiz e Varrer as 5 Plataformas:**
   - Identificar o mecanismo exato da falha antes de propor correção.
   - Se um bug foi reportado em 1 plataforma (ex.: Linux), **auditar imediatamente** Windows, macOS, Android e iOS para verificar se o defeito é universal ou possui variante equivalente nos adaptadores nativos.
3. **Respeitar Fronteiras Arquiteturais:**
   - **Nunca alterar o motor genérico (`lib/`, `modules/`)** quando a correção pertencer ao jogo (`games/<slug>/`, adaptadores de plataforma ou workflows), salvo autorização explícita do usuário.
   - Não misturar refatorações cosméticas ou features novas no mesmo commit do bugfix.
4. **Teste de Regressão Obrigatório (Regra Google Eng Practices):**
   - Todo bugfix de lógica, parser, persistência, UI-model ou política **DEVE** incluir (ou atualizar) um teste automatizado que reproduza o cenário do bug.
   - Sempre que possível, **executar o teste antes da correção** para comprovar que ele falha, aplicar o fix e provar que passa.
5. **Propagação Limpa entre Branches (`Fixes flow up/down`):**
   - Aplicar e validar na branch de desenvolvimento (`dev`), depois fazer `cherry-pick` limpo para a branch de distribuição (`hybrid`) sem divergência silenciosa.

---

## 3. Regras Obrigatórias para Implementação de Funcionalidades (`feat:`)

Ao implementar qualquer recurso novo (ex.: novo idioma, desbloqueio de finais/Replay, nova opção gráfica, suporte a novo jogo):

1. **Planejamento & Impacto Multiplataforma Antes do Código:**
   - Documentar quais das 5 plataformas são afetadas (`Windows`, `Linux`, `macOS`, `Android`, `iOS`) e qual é a adaptação nativa equivalente em mobile vs desktop (sem duplicar lógica de jogo).
   - Se adicionar textos na UI do launcher, atualizar **todos os idiomas suportados do launcher** (`EN`, `PT-BR`, `ES`, `RU`, `zh-CN` e novos idiomas que entrarem) — nunca deixar chaves faltando ou hardcoded em um único idioma.
2. **Commits Pequenos e Atômicos (Small CLs):**
   - Quebrar implementações grandes em commits pequenos (idealmente 50–300 linhas coesas por etapa), compiláveis e testáveis individualmente. Isso reduz risco de regressão e permite `git revert` cirúrgico sem conflito em cascata.
3. **Isolamento DEV vs DIST & Feature Flags:**
   - Recursos experimentais, incompletos ou ferramentas de diagnóstico **DEVEM** ficar atrás de flag de compilação/runtime e **compilados fora em `DIST`** (`KOTONOHA_DISTRIBUTION_BUILD=ON`).
   - Nunca deixar funcionalidade pela metade ativa em branch de distribuição.
4. **Compatibilidade Retroativa de Dados do Jogador (Regra Crítica):**
   - Saves (`Save/`, `GlobalFlag.DAT`), configurações (`Config.DAT`, `settings.json`, `Kotonoha.ini`) e arquivos editados pelo usuário são **sagrados**.
   - **Versionamento de schema independente:** nunca acoplar formato de save à versão do app; se um schema mudar, implementar migração sequencial (*staircase*: `v1 -> v2 -> v3`) mantendo compatibilidade retroativa.
   - **Forward-safety:** preservar chaves desconhecidas em `Config.DAT` e `settings.json` em vez de apagá-las.
   - **Escritas atômicas obrigatórias:** gravar sempre em arquivo temporário + flush + rename atômico; em caso de arquivo de configuração corrompido, fazer backup (`.corrupt`) antes de restaurar defaults — **nunca apagar silenciosamente saves do jogador**.
5. **Segurança Jurídica e de Assets:**
   - Nunca commitar, distribuir ou vazar GPKs comerciais originais (`Packs/`), mídia comercial (`.wmv`, `.ors`), chaves de assinatura, SDKs proprietários ou caminhos absolutos locais em repositórios públicos.

---

## 4. Commits e Changelog Padronizados

### Conventional Commits 1.0.0
Formato obrigatório de mensagem de commit:
```text
<tipo>(<escopo-opcional>): <descrição imperativa curta>
```
- `fix(...)`: correção de bug → implica `PATCH`.
- `feat(...)`: nova funcionalidade → implica `MINOR`.
- `feat!(...)` / rodapé `BREAKING CHANGE:`: quebra de compatibilidade → implica `MAJOR`.
- `perf`, `refactor`, `test`, `docs`, `ci`, `chore`, `build`: manutenção interna (só exige bump de versão se alterar binário/pacote distribuído).

### Keep a Changelog 1.1.0 (`CHANGELOG.md`)
- Manter sempre a seção `## [Unreleased]` no topo do `CHANGELOG.md`, acumulando mudanças conforme os commits entram.
- Agrupar entradas estritamente nas 6 categorias oficiais: **`Added`**, **`Changed`**, **`Deprecated`**, **`Removed`**, **`Fixed`**, **`Security`**.
- No dia da release, promover `## [Unreleased]` para `## [vX.Y.Z] - YYYY-MM-DD`, deixando uma nova `## [Unreleased]` vazia no topo e copiando o resumo para as Release Notes do GitHub.

---

## 5. Portões Obrigatórios Pré-Release (Release Gates — Anti-Regressão)

Nenhuma build pode ser publicada como release final sem passar por **todos os 5 portões abaixo**:

### Gate 1 — Integridade de Código e Metadados
- [ ] `git diff --check` limpo (sem espaços perdidos ou marcadores de conflito).
- [ ] `git diff --name-only -- lib modules` validado (vazio quando o escopo for apenas código do jogo).
- [ ] `python tools/ValidateBuildMetadata.py` → **OK**.
- [ ] `python tools/check_game_platform_isolation.py` → **OK**.
- [ ] Testes automatizados CTest (DEV e DIST, incluindo `SchoolDays.DistDebugAbsence`) **100% PASS** em `SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy`.

### Gate 2 — Compilação Limpa nas 5 Plataformas (Matriz Completa)
- [ ] **Windows (`x86_64`):** MSVC Release em diretório limpo (`--parallel 1`), `Subsystem = WINDOWS_GUI` em DIST, manifesto `<activeCodePage>UTF-8</activeCodePage>` embutido, 4 DLLs + EXE.
- [ ] **Android (`arm64-v8a`):** Gradle limpo, assinatura idêntica (`signer_sha256`), **100% alinhamento 16 KiB (`PT_LOAD`)**, provisionamento DIST validado.
- [ ] **Linux (`x86_64` + `arm64`):** CI `ubuntu-22.04` (`glibc 2.35+`), `libSDL3.so` com `DT_NEEDED` = `libc`+`libm` apenas (`dlopen` de áudio/vídeo), `KTNH_ASSETS_V1` + Xvfb/Mesa smoke PASS.
- [ ] **macOS (`arm64` + `x86_64`):** CI `macos-15` + `macos-15-intel`, `KTNH_ASSETS_V1` Mach-O, `codesign --verify --deep --strict --verbose=4` PASS, bundle autocontido.
- [ ] **iOS (`arm64`):** CI `macos-15` Xcode, Simulator `--ios-selftest` `ALL_PASS` (DEV) + smoke DIST sem flags DEV + IPA unsigned gerado.

### Gate 3 — Auditoria Forense dos Pacotes Finais
- [ ] Backup integral da entrega local anterior antes de substituir arquivos locais.
- [ ] `testzip() == None` em 100% dos ZIPs; symlinks POSIX e bits executáveis preservados em Linux/macOS.
- [ ] **Zero vazamento comercial:** nenhum dos 29 GPKs originais, `.wmv` ou `.ors` dentro dos pacotes.
- [ ] **Zero vazamento de idioma/assets:** checagem automatizada nos arquivos `.ass`/traduções (nenhum crédito em idioma errado) e ausência de `SPLASH.PNG` em builds `DIST`.
- [ ] **100% `SHA256SUMS.txt` PASS** verificado em disco após a montagem final.

### Gate 4 — Publicação Atômica e Imutável
- [ ] Criar nova **Draft Release** com nova tag SemVer (`vX.Y.Z`) — nunca sobrescrever tag antiga já publicada.
- [ ] Anexar todos os ativos `DIST` + `MANIFEST.json` + `SHA256SUMS.txt` (e manter add-ons como `LxH.GPK` com hash verificado).
- [ ] Atualizar `CHANGELOG.md`, `README.md` e `docs/BUILD-AUDIT.md` com o commit exato e os IDs de CI.
- [ ] Publicar a Draft Release atomicamente e validar a lista de ativos publicados.

### Gate 5 — Honestidade de QA & Protocolo de Hotfix Pós-Release
- [ ] **Nunca alegar validação em hardware real a partir de CI/CTest/Simulator.** Distinguir sempre: (a) verificação estática, (b) CTest/CI, (c) teste em GPU/dispositivo físico real.
- [ ] **Hotfix (Roll-Forward):** se um bug crítico for descoberto após a publicação, **NUNCA** apagar ou substituir os binários da tag publicada. Criar correção isolada + teste de regressão e publicar imediatamente `vX.Y.(Z+1)`.

---

## 6. Sustentabilidade a Longo Prazo (Manutenção Contínua)

1. **Pinning de Dependências e Toolchains:** fixar sempre commit do `vcpkg`, submódulos (`SDL`, `SDL_ttf`, `imgui`), versões de NDK/SDK/runners. **Nunca misturar upgrade de biblioteca/SDK com correção de bug urgente** — upgrades de toolchain exigem commit e rodada de testes dedicada.
2. **Política de Deprecação:** antes de remover uma opção, formato ou suporte a uma versão antiga de SO, marcar em `Deprecated` no `CHANGELOG.md` em pelo menos uma release `MINOR` e só remover na próxima `MAJOR`.
3. **Ciclo de Auditoria de Traduções:** manter distinção transparente entre traduções humanas/adaptadas e MTL; correções em massa de tradução entram como `PATCH` (se apenas correção de texto/contexto) ou `MINOR` (se adicionarem um novo idioma completo).
4. **Higiene de Branches a Longo Prazo:** manter `dev` (desenvolvimento) e `hybrid` (distribuição) sempre sincronizadas para fixes do jogo via cherry-picks pequenos, evitando dívida de merge acumulada; novos jogos/ports em estágio sensível permanecem isolados até atingirem seus próprios critérios de estabilidade `v0.x` → `v1.0.0`.
5. **Memória Viva e Imutabilidade Histórica:** nunca sobrescrever ou apagar relatórios históricos/forenses (`PORT_STATUS.md`, auditorias datadas, checkpoints anteriores); sempre anexar novos checkpoints datados preservando a rastreabilidade completa das decisões.
