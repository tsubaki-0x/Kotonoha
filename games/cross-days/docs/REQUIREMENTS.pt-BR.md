# Requisitos Permanentes — Cross Days × Kotonoha v3

**English (US):** [REQUIREMENTS.md](REQUIREMENTS.md)

Este documento consolida os **requisitos arquiteturais, funcionais e forenses permanentes** estabelecidos pelo proprietário do projeto para o desenvolvimento do port **Cross Days** no motor **Kotonoha v3**.

> **Regra obrigatória de preservação em handoffs e compactações:** todo agente, colaborador ou sessão que atuar em `games/cross-days/` **deve ler este documento e o diário universal** ([LABORATORY.pt-BR.md](LABORATORY.pt-BR.md)) antes de iniciar qualquer tarefa. Os requisitos `REQ-001`, `REQ-002`, `REQ-003`, `REQ-004`, `REQ-005` e `REQ-006` **não podem ser perdidos, flexibilizados ou silenciosamente alterados** em compactações de contexto, trocas de agente, handoffs ou novas etapas.

---

## Resumo executivo

| ID | Título | Status atual | Etapa principal |
|---|---|---|---|
| **REQ-001** | Interface inglesa por camadas exatas (`Layer 1` 21 GPKs retail + `Layer 2` recursos exatos de `Packs - english`, **com exceção autorizada restaurando a introdução retail original e `MENUBAR*.CMAP`/`BACKLOG` da Camada 1**) (`L-0064`, atualizado em `L-0091`..`L-0095`) | **PARCIAL EM DISTRIBUIÇÃO / IMPLEMENTADO EM CAMADAS EXATAS** (`28` superfícies PNG/Telop exatas de `Ex01.gpk` + `LOGO.PNG`/`LOGO.WMV`/`STARTSCRIPT.INI`/`CROSSDAYSOP.WMV` + `3` `MENUBAR*.CMAP` de 14 IDs e sprite `BACKLOG` da Camada 1 retail; zero traduções manuais `SDL_ttf`; créditos dos PNGs preservados; permanece parcialmente concluído em distribuição enquanto `Ex01.gpk` for dependência externa) | A5/A6 (`L-0091`..`L-0096`) |
| **REQ-002** | Preservação, proveniência e dupla baseline da `GlobalFlag.DAT` (aparentemente 100%) | **PRESERVADO, ENDURECIDO E VALIDADO EM DUPLA BASELINE** (original e cópia forense intocados; persistência atômica Windows validada em A4-M5 e A5; interoperabilidade completa de `Save*.DAT`/miniaturas em A6-R5) | A3.1, A4-M4/M5, A5 e A6-R5 |
| **REQ-003** | Auditoria, compatibilidade e reutilização da infraestrutura KTRF (`cross-days.ktnroute`) | **VALIDADO EXAUSTIVAMENTE + `23/23` FINAIS LIMPOS EM VM C++** (`lib/` e `school-days-hq.ktnroute` intocados; `cross-days.ktnroute` `625.076 B`/`16` seções com `CDBK`/`CDSP` validado em `31` rotas, `1.993` Next, `1.985` Back e **100% dos `23/23` finais limpos de New Game `(0,0)` reproduzidos ao vivo na VM KTRF C++ via correção `0x415eb0 -> 0x41bbe0`**) | A4-M4/M5, A6-R4 e A6-R7 |
| **REQ-004** | Legendas personalizadas (ASS/`libass`) e localização narrativa independente de `FONTDATA.DAT` | **INTEGRADO EM RUNTIME (EXCEÇÃO VISUAL AUTORIZADA — NÃO AUTORIZA INVENTAR UI DE ESCOLHAS)** (`SubtitleScene` + `libass` + `styles.ass` próprio integrados; tradução narrativa substitui apenas o texto mantendo integralmente o sistema original de escolhas) | A4-M2..M5, A5 e A6 |
| **REQ-005** | Paridade visual, interativa, comportamental, sonora e **reprodução integral de Skip/velocidades, fades 3-estágios `START`/`Skip`/`Back`/`SuperSkip`, `X`/`Alt+F4`/`Ctrl+Q` ExitConfirm, `InputIdleCursorManager`, saída Replay RMB/ESC, FSM somente-software `SomCon` Pause/Resume/Seek, portão estrito `SaveVersion 1.0f`/`0.0f` identificável, animações `BaseSheet` de menus/popups, escolhas originais, notas musicais da MenuBar, continuidade de cenas e bocas ABC** (`L-0085`, ampliado em `L-0091`..`L-0114`) | **IMPLEMENTADO ATÉ A6-R11 (`A6-R7` APROVADO PELO PROPRIETÁRIO NO ESCOPO TESTADO; `A6-R8`/`A6-R9`/`A6-R10`/`A6-R11` AUTOMATIZADOS AGUARDANDO QA GPU+ÁUDIO)** (QA humano em GPU real, DPI real do Windows e áudio audível obrigatório em `qa-experimental-a6-r11` e `qa-runtime-a6-r7-abc`) | A5 e A6-R1..R11 (`L-0091`..`L-0114`) |
| **REQ-006** | Engenharia reversa sistemática, rastreabilidade e validação independente (`L-0093`..`L-0114`) | **EM EXECUÇÃO INCREMENTAL (`A6-R0`..`A6-R11` CONCLUÍDOS; `schema 11.0.0`)** (visões `4.640` comparável / `4.644` expandida / `4.868` bruta -> `4.867` verdadeira removendo `1` artefato UTF-16LE `0x45005b`, `EVIDENCE_INDEX.json` `schema 6.0.0` `125` arquivos, `vtables-audit.json` `118` vtables, `22` classes, `127` campos, `33` subsistemas sob 10 critérios [`12 CLOSED_VERIFIED`, `8 CLOSED_WITH_JUSTIFIED_EXCEPTIONS`, `11 OPEN_GAPS`, `2 SPECIFIED`], `100%` `U2+` em `4.640` e `4.867` / `0` em massa, Rota 30 `385K` vs `380K` provada, aliasing `ORSExecutor+0x218` provado, `11` modelos C++17 + `RetailLayouts.hpp` PASS, `28/28` CTests incl. suíte diferencial real) | A6 (`L-0093`+) |

---

## REQ-001 — Interface inglesa nativa integrada (`L-0064`)

### 1. Origem
- Requisito definitivo registrado pelo proprietário em `L-0064` (`2026-11-24`), ratificado em A1, A2, A3 e consolidado permanentemente em A3.1 (`L-0071`/`L-0072`).

### 2. Descrição e escopo
- **Diretriz definitiva por camadas (`L-0091`/`L-0092`):** a metodologia de traduzir manualmente telas da interface com `SDL_ttf`, redesenhar rótulos ou cobrir áreas com retângulos de cor foi **expressamente rejeitada**. `REQ-001` exige uma **arquitetura de resolução em duas camadas** sobre os recursos reais do jogo e do patch inglês fornecido pelo proprietário:
  - **Camada 1 (Base Retail Intocada):** os **21 GPKs retail originais** (`D:\Cross Days - Retail Limpo\Packs`), montados em modo estritamente somente-leitura, nunca modificados.
  - **Camada 2 (Sobreposição Exata do Patch Inglês):** os **recursos exatos e inalterados** de `Ex01.gpk` (e redirecionamentos reais documentados de `SysENGMenu.dll` / `CrossDaysENG.exe` / `Ini.gpk`), resolvidos deterministicamente em precedência `Camada 2 -> Camada 1` pelo `AssetProvider` do Kotonoha quando o diretório somente-leitura do patch (`--english-patch`) está montado e `--ui-lang en` está ativo — sem depender da execução de `CrossDaysENG.exe`, da carga binária de `SysENGMenu.dll` ou da alteração de `Ini.GPK` ou dos 21 GPKs retail.
- **Preservação integral de arte e créditos do patch + Exceção expressamente autorizada da introdução original (`L-0093`):** **NÃO** traduzir, **NÃO** redesenhar, **NÃO** cobrir texto com retângulos, **NÃO** alterar cores nem remover atribuições/créditos já existentes dentro dos PNGs reais do patch (como `System Mod 1.0` / `Juan Ochoa 2018` em `OPTION.PNG`), e **NÃO** adicionar assinaturas ou créditos novos. **Exceção autorizada pelo proprietário (`L-0093`):** remover da Camada 2 **exclusivamente** as substituições de introdução (`SYSTEM/SYSTEM/LOGO.PNG` e `SYSTEM/SYSTEM/LOGO.WMV` -> `Ex01/GENERAL/LOGO.*`), restaurando a introdução retail original (`System/System/Logo.wmv`, `System/System/Logo.png`, `STARTSCRIPT.INI` e `System/System/CROSSDAYSOP.WMV`) dos 21 GPKs intactos, mantendo todas as demais superfícies inglesas aprovadas da Camada 2 inalteradas. Além disso, os hitmaps `MENUBAR*.CMAP` utilizam os arquivos retail de `14` IDs (`1..14`, corrigindo a omissão do ID 12 e o typo `MenuNar_Wide_Full.cmap` do patch) e o rótulo `BACKLOG` (ID 12) utiliza o sprite original inglês da Camada 1 (`System.GPK:MENUBAR/MENUBAR_CHIP.PNG`, `(201, 229, 98, 19)`), sem nenhum texto `SDL_ttf` inventado.
- **Separação rigorosa entre implementação técnica e direitos de redistribuição pública:** o código em camadas resolve o `Ex01.gpk` privado fornecido localmente pelo usuário/proprietário em modo somente-leitura; **nenhum arquivo comercial retail ou do patch é versionado no Git/GitHub nem distribuído em releases públicos** sem revisão e autorização legal explícita.
- Áreas intocadas pelo patch (`BackLog`, `Option/SomCon`, `TitleBase`, `Replay_Thm01..04`, `End_*`, `SysBase`, slots vazios de `Save/Load`) resolvem 100% da Camada 1 retail, sem invenções.
- A narrativa japonesa permanecerá preservada; este requisito **não exige** tradução integral da narrativa (`REQ-004` permanece independente).

### 3. Critérios objetivos de aceitação
1. Em modo inglês (`--ui-lang en` com `--english-patch` apontando para o diretório somente-leitura do patch), cada recurso redirecionado da Camada 2 (`33` recursos mapeados no manifesto determinístico) é carregado byte a byte com SHA-256 e pixels **100% idênticos** ao `Ex01.gpk` original antes das transformações de resolução, sem traduções manuais `SDL_ttf` nem retângulos de cobertura sobre UI estática.
2. Em modo japonês (`--ui-lang ja`) ou sem Camada 2 montada, o port opera 100% sobre a Camada 1 (os 21 GPKs retail intactos).
3. Nenhum arquivo dos 21 GPKs retail nem dos 4 arquivos de `Packs - english` é modificado em disco, e nenhum binário/asset proprietário ou do patch é copiado para o Git.
4. O único defeito técnico corrigido no mapeamento de caminho do patch é o typo `MenuNar_Wide_Full.cmap` de `SysENGMenu.dll`, resolvido diretamente para a entrada real `Ex01/ENG/MENU/MENUBAR_WIDE_FULL.CMAP` existente em `Ex01.gpk` (sem alterar o arquivo).
5. A narrativa japonesa dos 21 Packs retail permanece acessível e inalterada.

### 4. Restrições de segurança e integridade
- Utilizar **somente recursos próprios ou devidamente licenciados**; nunca embutir binários, imagens, fontes ou assets proprietários de terceiros ou do patch sem autorização.
- Overlay externo (`--asset-overlay`) só pode ser usado como experimento de pesquisa, nunca como dependência obrigatória da distribuição final.
- Não modificar `Ini.GPK`, `Script.GPK` nem qualquer dos 21 GPKs retail originais.
- Não confundir geometria `.cmap` com fidelidade visual completa (validar renderização real em GPU separadamente).

### 5. Dependências
- Leitor GPK somente-leitura isolado em `games/cross-days/` (A4 Marco 1) com limites alinhados ao oráculo Python (`16 MiB` índice comprimido / `32 MiB` decodificado).
- Decodificador `FONTDATA.DAT` retail (`22.421` glifos) + renderização de UI própria/licenciada em inglês.
- Arquitetura compartilhada Windows + Android (sem duplicar lógica de jogo).

### 6. Status atual
- **ESPECIFICADO** (análise estática A1–A3 concluída: 20 substituições DLL + 5 chaves EXE + 11 áreas de UI + 72 `.cmap` + `FONTDATA.DAT` mapeados; **0 código de produção C++ implementado**).

### 7. Etapa responsável pela implementação
- **A4 Marco 3** (protótipo de menu com assets próprios e dados simulados), **A4 Marco 4** (interface nativa inglesa funcional com contratos reais) e **A4 Marco 5+** (integração progressiva com subsistemas validados de áudio/script/persistência/roteamento).

### 8. Evidências exigidas para conclusão
- Testes sintéticos e diferenciais da resolução nativa de UI (allowlist, fallback seguro, zero dependência dos 4 arquivos do patch).
- Execução verificada com os 21 GPKs retail originais em diretório isolado (conferência de hashes pós-execução = 100% intactos).
- Verificação visual em GPU real (Windows) e, posteriormente, hardware físico Android, distinguindo claramente validação estática, CTest, protótipo simulado e menu funcional real.

---

## REQ-002 — Preservação, proveniência e dupla baseline da `GlobalFlag.DAT` (aparentemente 100%)

### 1. Origem
- Informado pelo proprietário durante a revisão de A3 (`2026-11-24`): a `GlobalFlag.DAT` do Cross Days em `D:\Cross Days - Retail Limpo\Save\GlobalFlag.DAT` foi substituída manualmente por uma versão aparentemente com 100% de progresso durante o período de pesquisa A3. Formalizado como requisito permanente em A3.1 (`L-0071`/`L-0072`).

### 2. Descrição e escopo
- A `GlobalFlag.DAT` presente na pasta retail limpa **não** pertence a uma instalação virgem e **não** pode ser assumida como 100% completa sem validação empírica futura contra a lógica real de `RouteProc.dll` e `SystemMenu.dll`.
- Uma cópia privada, isolada e identificada da `GlobalFlag.DAT` atual foi preservada em laboratório fora do Git, sem modificar ou sobrescrever o arquivo pessoal do proprietário.
- A ausência de uma `GlobalFlag.DAT` virgem comprovada permanece registrada explicitamente (`RETAIL-MANIFEST.json` não inclui `GlobalFlag.DAT`, pois o arquivo é gerado em runtime).
- Futuros testes de desbloqueios, `RouteMap`, `Replay`, finais, `AllClear` e persistência devem operar em **duas baselines independentes e isoladas**:
  1. **Baseline A (Estado Virgem Sintético/Limpo):** `GlobalFlag.DAT` vazia ou sintética controlada em diretório `--documents`/`--config` descartável.
  2. **Baseline B (Cópia Isolada Aparentemente 100% do Proprietário):** cópia descartável derivada da referência preservada `forensic-refs/globalflag-owner-apparent-100pct/GlobalFlag.DAT`, usada exclusivamente em diretórios temporários isolados.

### 3. Critérios objetivos de aceitação
1. Localização exata, tamanho (`50.560 B`), timestamp e SHA-256 (`59C9D9EDA90E8F553B50D9E9F09E2B542BA6264C2F01DF70D36B86A44F57EC75`) registrados localmente e em manifesto privado de proveniência (`GLOBALFLAG-PROVENANCE.json`).
2. Cópia privada isolada preservada em `D:\Dev\_research\CrossDays-Laboratory-20261123\forensic-refs\globalflag-owner-apparent-100pct\GlobalFlag.DAT` com verificação SHA-256 = **100% MATCH** e arquivo original do proprietário intocado.
3. Ausência de baseline virgem comprovada documentada com clareza (sem confundir o arquivo de `D:\Cross Days\crossdays_guda\Save\GlobalFlag.DAT`, de procedência externa/não validada, como baseline virgem).
4. Plano reproduzível para validação futura de formato binário `FlgH`, chaves de cenas (`1.681` presentes no arquivo vs `1.679` de `_GetScriptMax@0` vs `2.031` `.ORS` em `Script.GPK`), checkpoints `SP*` (`77`), desbloqueios de Replay (`REPN_*`), `AllClear`/`EndClear`/`EndNo` e compatibilidade de escrita/leitura em diretórios descartáveis.

### 4. Restrições de segurança e integridade
- **Nunca** alterar, sobrescrever, migrar ou apagar a `GlobalFlag.DAT` ou `Config.DAT` pessoais do proprietário nem os saves do School Days HQ.
- **Nunca** versionar `GlobalFlag.DAT`, dumps completos de chaves/valores pessoais ou saves privados no Git, em relatórios públicos ou em serviços externos.
- **Nunca** declarar que a `GlobalFlag.DAT` atual representa 100% comprovado antes da validação empírica da tabela completa de flags/finais/cenas na etapa R6.
- Todos os futuros testes devem usar `--documents` e `--config` apontando para diretórios descartáveis.

### 5. Dependências
- Engenharia reversa completa de persistência (`FlgH`, `SLog`, `Config.DAT`) e regras de desbloqueio em `SystemMenu.dll` / `CrossDays.exe` / `RouteProc.dll` (etapas **R5** e **R6**).
- Reconciliação exata de `_GetScriptMax@0 = 1.679`, `2.031` entradas `.ORS` em `Script.GPK` e `1.681` chaves de cena observadas na `GlobalFlag.DAT` preservada.

### 6. Status atual
- **PRESERVADO E AUDITADO (metadados seguros em A3.1):** cópia privada isolada validada por SHA-256; formato binário `FlgH` confirmado como estruturalmente legível (`50.560/50.560 B`, `1.808` entradas); **validação semântica de completude 100% e escrita em runtime ainda não realizadas**.

### 7. Etapa responsável pela implementação
- **A3.1** (preservação e manifesto privado — concluído), **R5/R6** (RE estática das regras de desbloqueio, Replay, RouteMap e persistência) e **A4 Marcos futuros de persistência/QA** (testes sintéticos e validação em dupla baseline isolada).

### 8. Evidências exigidas para conclusão
- Manifesto privado `GLOBALFLAG-PROVENANCE.json` com SHA-256 conferido antes e depois de qualquer operação.
- Testes automatizados C++ comprovando round-trip `FlgH` seguro em fixture sintética virgem e em cópia descartável da baseline do proprietário (sem tocar nos originais).
- Relatório empírico confirmando exatamente quais flags de cena, `SP*`, `REPN_*`, finais (`ENDLIST.INI`: `23`) e `AllClear` são lidas, gravadas e validadas pelo port.

---

## REQ-003 — Auditoria, compatibilidade e reutilização da infraestrutura KTRF (`cross-days.ktnroute`)

### 1. Origem
- Requisito permanente estabelecido pelo proprietário e ChatGPT na revisão de A3 (`2026-11-24`), determinando que o Cross Days não reinvente a infraestrutura de roteamento já validada no Kotonoha e avalie com evidência o uso de KTRF e a geração futura de `games/cross-days/game-assets/cross-days.ktnroute`.

### 2. Descrição e escopo
- Auditar integralmente, em modo somente-leitura, a infraestrutura KTRF existente no Kotonoha (`lib/include/Kotonoha/parsers/Ktrf*.h`, `lib/include/Kotonoha/routing/Ktrf*.h`, `lib/src/parsers/Ktrf*.cpp`, `lib/src/routing/Ktrf*.cpp`, `lib/include/Kotonoha/script/KtrfScript.hpp`, `games/school-days/` e empacotamento Android).
- Determinar com precisão o que é **100% genérico e reutilizável em `lib/`** (container KTRF `0.1`, parser/validador typed-core de 14 seções, `Kotonoha_KtrfBuild`, `KtrfRuntime`, `KtrfRouter`, `KtrfAdapter`) versus o que é **específico de School Days HQ** (`SchoolDaysKtrfProfile`, `SchoolDaysBackRules`, `SchoolDaysRouteMapOracle`, `SchoolDaysPersistence`, `SchoolDaysReplayModel`, `school-days-hq.ktnroute`).
- Projetar uma estratégia determinística, versionável e sem dados proprietários para gerar, validar e consumir o futuro `games/cross-days/game-assets/cross-days.ktnroute` após a RE estática completa de `RouteProc.dll` + `Script.GPK` (etapa **R5**).

### 3. Critérios objetivos de aceitação
1. Auditoria completa e baseada em código-fonte da versão, seções (`META`, `STRS`, `NSPC`, `FEAT`, `ENTR`, `VARS`, `RSRC`, `HOOK`, `ENDG`, `EXPR`, `EFFT`, `CHOI`, `NODE`, `TRAN`, mais opcionais `EXTN`/`DBUG`), operadores suportados (`eq`, `ne`, `gt`, `le`, `and`, `or`), limitações reais (ex.: `KtrfAdapter` exige `argument_count == 0` em hooks; ausência de seções `ROUTE`/`SP` dedicadas) e compatibilidade Windows + Android via `SDLFileSource` + `kotonoha_preload_asset`.
2. Matriz rigorosa de compatibilidade **KTRF × Cross Days** separando o que encaixa diretamente, o que exige perfil específico `overflow.cross-days` em `games/cross-days/` e o que pode exigir extensão retrocompatível (somente se comprovado em R5).
3. Proposta determinística de pipeline para gerar `games/cross-days/game-assets/cross-days.ktnroute` a partir de evidência estática de `RouteProc.dll` + metadados de `Script.GPK` + `Ini.GPK` (`ENDLIST.INI` = `23` finais; `FEELINGSCRIPT.INI`/`STANDERDSCRIPT.INI` = `4` flags de sentimento `999`/`998`/`000`/`997`), sem jamais reusar dados do School Days HQ.
4. Reconciliação explícita e sem suposições entre as `2.031` entradas `.ORS` de `Script.GPK`, `_GetScriptMax@0 = 1.679` e as `1.681` chaves de cena observadas na `GlobalFlag.DAT` preservada.

### 4. Restrições de segurança e integridade
- **Nunca** modificar `games/school-days/game-assets/school-days-hq.ktnroute`, `games/school-days/` ou `lib/` durante A3.1 ou sem autorização explícita e regressão completa do School Days HQ.
- **Nunca** inserir nomes, constantes ou perfis específicos de Cross Days em `lib/` (manter perfil `overflow.cross-days` em `games/cross-days/`).
- **Nunca** incluir texto narrativo, diálogos ou conteúdo comercial dentro de `cross-days.ktnroute` (somente grafo lógico de roteamento, IDs técnicos, expressões, efeitos, hooks e localizadores de cena).
- **Nunca** reutilizar tabelas, cenas, checkpoints `SP` ou flags do School Days HQ como dados do Cross Days.
- Respeitar sempre os limites reais do oráculo Python (`16 MiB` índice comprimido / `32 MiB` decodificado) na leitura de GPKs.

### 5. Dependências
- **R5 (RE estática integral de `RouteProc.dll` MDF vs 385K + `Script.GPK`):** extração verificada de todas as regras de `_GetNextScriptFile@8`, `_GetBackScriptFile@8`, `_CheckScript@8`, `_GetRouteMapPage@8`, `_GetStory@4`, `_ZeroReset@4`, callbacks `00`/`2C`/`38` (ou equivalentes Cross Days) e tabela real de cenas/checkpoints `SP`.
- Validação de se os 6 operadores atuais de `KtrfRuntime` (`eq`, `ne`, `gt`, `le`, `and`, `or`) e hooks com `0` argumentos bastam para o Cross Days ou se exigem extensão retrocompatível em `lib/`.

### 6. Status atual
- **AUDITADO E ESPECIFICADO (A3.1):** toda a pilha KTRF em `lib/` e `games/school-days/` foi auditada diretamente do código-fonte; metadados de `school-days-hq.ktnroute` (`1.767.012 B`, SHA-256 `55783083...`) e de `Ini.GPK`/`Script.GPK` do Cross Days foram inspecionados; **nenhum `cross-days.ktnroute` gerado ainda** (aguarda R5).

### 7. Etapa responsável pela implementação
- **A3.1** (auditoria e estratégia — concluído), **R5** (extração formal das regras de `RouteProc.dll` + reconciliação de `Script.GPK`), e **A4+ (Marco de Roteamento KTRF)** para geração determinística de `games/cross-days/game-assets/cross-days.ktnroute`, criação de `CrossDaysKtrfProfile`/`CrossDaysKtrfSession` em `games/cross-days/` e validação cruzada Windows + Android.

### 8. Evidências exigidas para conclusão
- Gerador determinístico reproduzível (execução repetida produz exatamente o mesmo SHA-256) com suíte de testes unitários.
- `Kotonoha_KtrfValidateDocument()` e `Kotonoha_KtrfValidateTypedCore()` aprovando `cross-days.ktnroute` com `0` erros.
- Comparação diferencial das transições, finais (`23`), sentimentos (`4` flags), checkpoints `SP` e cálculo de conclusão (`_GetScriptMax@0 = 1.679`) contra as regras extraídas de `RouteProc.dll`, mantendo 100% da suíte CTest do School Days HQ verde.

---

## REQ-004 — Legendas personalizadas (ASS/`libass`) e localização narrativa independente de `FONTDATA.DAT`

### 1. Origem
- Determinação permanente do proprietário incorporada à etapa A3.1 (`L-0073`/`L-0074`, `2026-11-24`), estabelecendo que o futuro port do Cross Days deve reutilizar a infraestrutura de legendas personalizadas (`ASS`/`libass`) e localização narrativa já existente no Kotonoha, sem depender de `FONTDATA.DAT` para renderização de diálogos.

### 2. Descrição e escopo
- Reutilizar a infraestrutura genérica do motor em `lib/` (`SubtitleScene`, `AssStyle`, `ForcedSubtitleRenderer`, `Translation`, `Kotonoha_SceneTick` 24 fps) para renderizar diálogos narrativos em **Windows e Android** com a mesma lógica compartilhada, evitando duplicar o sistema de legendas do School Days HQ.
- Criar um arquivo próprio `games/cross-days/game-assets/styles.ass` com estilos e cores individuais para os personagens do Cross Days (`88` rótulos distintos de falante em `PrintText` e `93` códigos curtos em `PlayVoice` observados nos `2.031` `.ORS` retail), preservando a identificação canônica de falante independentemente do idioma traduzido.
- **Separação rigorosa de mecanismos:** localização de interface (`REQ-001`) e tradução narrativa (`REQ-004`) devem permanecer **independentes e compatíveis** entre si.
- Quando nenhuma tradução narrativa estiver selecionada, **preservar e exibir integralmente os textos japoneses originais** (convertidos de CP932/Shift-JIS para UTF-8).
- Suportar Unicode completo (japonês, latino/diacríticos para inglês/espanhol/português, cirílico, CJK) via `libass` + `SDL_ttf` + fontes empacotadas/sistema (`FileResolver`, `SystemFontFile.java` no Android, fallback CJK no Windows).
- Reutilizar o conceito de backend de traduções JSON (`Kotonoha::Translation` + chaves contextuais `@ors:<ordinal>:<slot>`) e futuros packs GPK de tradução narrativa, respeitando as diferenças estruturais comprovadas de Cross Days (ORS `quoted-comma` em CP932, `EndRoll` com `2` campos, quebras `\n` em `4.402` linhas, e ausência de DLC LxH).
- Preservar a sincronização original de 24 fps (`max_frame = 23`) entre diálogos (`PrintText`), voz (`PlayVoice`), vídeo (`PlayMovie`), SFX/BGM, fades (`BlackFade`/`WhiteFade`), `MoveSom` e escolhas (`SetSELECT`), bem como integração limpa com `BackLog`, `Replay`, `Save`/`Load`, `Skip`/`SuperSkip` e `TextView`.
- **`FONTDATA.DAT`:** **não** deve ser dependência obrigatória para renderização de diálogos. Permanece preservado e documentado (RLE `48×48`, `22.421/22.421` glifos validados em A3) como referência técnica do jogo original para eventuais usos auxiliares ou validação de fidelidade.

### 3. Critérios objetivos de aceitação
1. Diálogos de cenas `.ORS` do Cross Days são renderizados via `Kotonoha::SubtitleScene` (`libass`) usando `games/cross-days/game-assets/styles.ass`, com zero dependência obrigatória de `FONTDATA.DAT`.
2. Sem tradução narrativa selecionada, todos os diálogos e escolhas exibem o texto japonês original dos 21 GPKs retail (CP932 → UTF-8 fiel, `\n` normalizado para quebra ASS `\N`).
3. Com tradução narrativa selecionada (JSON por nó/`@ors:<ordinal>:<slot>` ou GPK compatível de tradução), a troca de idioma narrativa ocorre sem alterar a cor/estilo do personagem em `styles.ass` e sem interferir no idioma da interface (`REQ-001`).
4. Suporte Unicode validado em Windows e Android para japonês, inglês, português (`pt-BR`), espanhol (`es`) e demais sistemas de escrita suportados pelo motor.
5. Sincronização fiel a 24 fps com `PlayMovie`/`PlayVoice`/`SetSELECT`/fades e integração comprovada com `TextView=Off`, `BackLog` (incluindo truncamento em mudança/retorno de cena), `Replay`, `Save`/`Load` e `Skip`/`SuperSkip`.

### 4. Restrições de segurança e integridade
- **Nunca** modificar `games/school-days/game-assets/styles.ass`, `lib/` ou `games/school-days/` nesta etapa ou sem validação de regressão integral do School Days HQ.
- **Nunca** copiar estilos/personagens do School Days HQ ou lógica específica de DLC LxH para o Cross Days.
- **Nunca** inserir diálogos comerciais extraídos de `Script.GPK` no repositório Git, em `styles.ass` ou em fixtures públicas.
- Não descartar a documentação técnica de `FONTDATA.DAT` produzida em A2–A3.

### 5. Dependências
- Extensão ou parser dedicado para ORS `quoted-comma` / CP932 do Cross Days (`111.170` linhas em `2.031` arquivos, `EndRoll` de `2` campos, `\n` → `\N`) preservando 100% de compatibilidade do parser TAB/UTF-8 atual em [Ors.cpp](../../../lib/src/parsers/Ors.cpp) para o School Days HQ.
- Mapeamento completo dos `88` rótulos de falante (`PrintText`) e `93` códigos curtos (`PlayVoice`) na etapa R3 para autoria de `games/cross-days/game-assets/styles.ass`.
- Integração com `cross-days.ktnroute` (`REQ-003`) para resolução estável de `nodeId` nas traduções JSON.

### 6. Status atual
- **AUDITADO E ESPECIFICADO (A3.1):** toda a pilha de legendas e localização em `lib/`, `games/school-days/` e Android foi auditada diretamente do código-fonte; censo estrutural dos `2.031` `.ORS` do Cross Days (`111.170` linhas) comprovou formato `quoted-comma` CP932, 24 fps, `13` comandos (`0` desconhecidos), `88` falantes, `93` códigos de voz e `4.402` quebras `\n`; **0 código C++ implementado**.

### 7. Etapa responsável pela implementação
- **A4 Marco 2** (parser ORS `quoted-comma`/CP932 isolado em `games/cross-days/` + `styles.ass` inicial + testes sintéticos `SubtitleScene`/`Translation`), **A4 Marco 4** (`BackLog`/escolhas Unicode integrados à UI nativa e persistência dupla baseline) e **A4 Marco 5+** (sincronização completa com vídeo/áudio, `Replay`, `Save`/`Load`, `Skip` e backend JSON/GPK multi-idioma em Windows + Android).

### 8. Evidências exigidas para conclusão
- Testes sintéticos C++ cobrindo: parser ORS `quoted-comma` CP932 → UTF-8 (`\n` → `\N`), `AssStyle::load` sobre `games/cross-days/game-assets/styles.ass`, preservação de cor por falante sob troca de tradução, preservação do japonês original sem tradução, e rejeição fail-closed de JSON/GPK malformados.
- Testes de sincronização 24 fps (`TextView`, `BackLog`, `Replay`, `Save`/`Load`, `Skip`, escolhas) e verificação visual em GPU real (Windows) e hardware Android, mantendo 100% da suíte CTest do School Days HQ verde.

---

## REQ-005 — Paridade visual e comportamental com Cross Days original

### 1. Origem
- Determinação permanente do proprietário após o primeiro QA humano da build experimental A4-M5 (`L-0085`, `2026-11-24`), no qual foram aprovados boot PowerShell, ausência de crash inicial, mecânica dos botões experimentais, New Game, fluidez de vídeo e escolhas iniciais, mas **reprovadas** a fidelidade visual da interface (rejeição expressa dos painéis retangulares genéricos e contadores técnicos inventados) e a continuidade de áudio em transições naturais entre cenas.
- **Diretriz fundamental:** estamos portando o Cross Days original para o motor Kotonoha v3 — **não** estamos criando um novo Cross Days, remake visual, releitura ou interface moderna livremente inspirada.

### 2. Descrição e escopo
- O jogador deve reconhecer fielmente a experiência original do Cross Days ao utilizar o port, sem alterações arbitrárias de interface, organização visual, posicionamento, assets, animações, efeitos sonoros, temporização, comportamento de navegação ou apresentação.
- A implementação interna pode ser moderna, modular e diferente do código original (C++17, SDL3, FFmpeg, KTRF), mas **toda aparência e comportamento observável** devem permanecer equivalentes aos do jogo original.
- **Diferenças permitidas (exclusivamente as expressamente autorizadas pelo proprietário):**
  1. Uso do motor Kotonoha v3;
  2. Uso do KTRF como infraestrutura interna de roteamento (`REQ-003`);
  3. Interface inglesa integrada conforme `REQ-001` (reproduzindo fielmente a identidade visual e a funcionalidade conjunta do patch inglês sobre os 21 GPKs originais, sem depender dos 4 arquivos do patch);
  4. Legendas personalizadas ASS/`libass` conforme `REQ-004` (sem dependência obrigatória de `FONTDATA.DAT` para diálogos, preservando tempos, eventos e condições originais);
  5. Infraestrutura universal de localização;
  6. Portabilidade entre plataformas (Windows, Android, etc.);
  7. Correções técnicas explicitamente aprovadas pelo proprietário.
- **É proibido** introduzir outras alterações perceptíveis por iniciativa própria, substituir a interface original por painéis SDL3/TTF genéricos ou exibir painéis/contadores de diagnóstico na interface padrão do jogador (informações de debug ficam restritas a mecanismos de diagnóstico explicitamente ativados).

### 3. Critérios objetivos de aceitação
1. Todas as telas da interface original (`Title`, `Save`, `Load`, `Replay`, `RouteMap`, `BackLog`, `Options`, `SomCon`, `Exit`, `MenuBar`, popups, telops, escolhas, créditos, carregamentos) utilizam os assets exatos da Camada 1/Camada 2, posicionamentos, escalas, estados visuais (`normal`/`hover`/`pressed`/`disabled`), sons, animações, fades, ordem de composição, callbacks e regras de resolução comprovados por engenharia reversa estática dos binários e GPKs originais.
2. **Reprodução integral do sistema original de escolhas (`L-0095`, obrigatório em toda compactação/handoff):** é expressamente **proibido** substituir o sistema de escolhas por uma interface genérica ou interpretação própria do agente apenas porque o KTRF roteia a decisão corretamente. O port deve reproduzir fielmente os recursos, layout, variantes (`SELECT_1`/`SELECT_2`/`FULL`/`NOTE`), renderização (sprites/primitivas/texto), animações/fades, relógio/contagem regressiva, interação de mouse/teclado, efeitos sonoros (confirmação, cancelamento, timeout), interação com `MenuBar`/`Pause`/`Skip`/`Back`/velocidades e efeitos narrativos do sistema original de escolhas de `CrossDays.exe`. A infraestrutura autorizada de legendas `REQ-004` e localização narrativa substitui exclusivamente o texto das opções quando uma tradução está ativa, sem alterar apresentação, layout, duração ou comportamento original.
3. **Paridade sonora de interface (`L-0091`/`L-0092`, atualizado com autorização do proprietário `QA-A6R5-MENUBAR-01` em `L-0103`/`L-0104`):** todo efeito sonoro de UI (`SeCancel`/`0`, `SeSelect`/`1`, `SeClick`/`2`) reproduz estritamente a matriz de eventos provada via Ghidra 12.2 em `SystemMenu.dll`, `SysENGMenu.dll` e `CrossDays.exe` — incluindo silêncio absoluto no hover dos 7 menus tela-cheia (`Title`, `Save`, `Load`, `Replay`, `RouteMap`, `BackLog`, `Options`), `SomCon` e `SetSELECT`, **mais a sequência musical cíclica de 41 notas exclusiva da `MenuBar` autorizada pelo proprietário (`Bgm/CD_BGM/cdbgm03_01..41.ogg`, `FUN_1000ee90`/`0x1000dc30`/`0x1000c9c0`/`host+0x44` `0x412c60`, pool concorrente de 8 slots em `SeVolume`, taxa fixa `1.0x`, ciclo `41 -> 01`, botões desabilitados silenciosos)**, silêncio em navegação por setas, roda do mouse no BackLog e cliques em itens bloqueados/vazios/desabilitados, `SeClick` em botões válidos (incluindo `CLOSE` e `NO`), `SeCancel` em RMB/ESC e cancelamento de escolha, e `SeSelect` exclusivamente na confirmação de escolha `SetSELECT`.
4. O comportamento observável dos subsistemas/fluxos auditados em A5-D e A6 (incluindo transição original `START -> Gameplay` em fade-to-black linear de `1000 ms` + fade-in da Title, transições de cena sem flashes nem fades artificiais, sistema original de animação de bocas ABC `ImageChar` + `Voice` e continuidade de voz/BGM/SE/vídeo em transições naturais, Skip, Back e Load) corresponde ao comportamento comprovado do jogo original.
5. A aprovação de testes automatizados unitários/E2E nunca substitui a verificação de paridade visual, sonora e comportamental frente às evidências originais e ao QA humano.

### 4. Restrições de segurança e integridade
- Preservar integralmente `REQ-001`..`REQ-004`, os 21 GPKs retail originais, saves pessoais e `GlobalFlag.DAT`.
- Não redistribuir assets proprietários sem revisão de direitos; não presumir comportamento original sem evidência estática verificável; registrar lacunas antes de implementar soluções visuais.
- Não usar a própria implementação atual do port como oráculo de si mesma.

### 5. Status atual e etapa responsável
- **IMPLEMENTADO E AUDITADO INDEPENDENTEMENTE ATÉ A6-R20 (`L-0091`..`L-0132`):** paridade de camadas, correção de coordenadas/hitboxes/DPI, sprites exatos (`OPTION_CHIP` MIN/MAX, `REPLAY_THM` hover, `MENUBAR_CHIP` desabilitados + `BACKLOG`, `ROUTEMAP*_CHIP` orbes), sistema original de escolhas (`SetSELECT`), notas musicais cíclicas `cdbgm03_01..41.ogg` exclusivas da MenuBar, matriz `Skip`/`SuperSkip`/`x1..x32`, transição 3 estágios `START -> Gameplay` (`BlackHoldInit` `50 ms` e `0,15 s` último frame preservadas como heurísticas), transições manuais `FUN_00417a80` (`1000 -> 100 -> 1000 ms`) preservando `0 ms` sem flashes no `[Next]`, interceptação de `WM_CLOSE` -> `ExitConfirm` (ZERO edições em `lib/`), `BaseSheet` (`500/750/500/0 ms`), BackLog `0x10003640` `+-3`, **SomCon permanentemente preservado como `OWNER_EXCLUDED_FEATURE` (`SUB-30` + `0x1000b500`; `3` hooks históricos `U5` de `SUB-30` rebaixados para `U3` em A6-R20)**, `InputIdleCursorManager` (`3000 ms`), saída imediata de Replay por RMB/ESC, `SLog::ClearHistory` (KTRF de produção intacto), portão `SaveVersion 0.0f` (`legacy_identification_heuristic`) + `GlobalFlag.DAT` atômico, `Config.DAT` 18 chaves (`[UseAgate]="0"` passivo), **`SUB-17` mantido estritamente em `PENDING_LEVEL3_PCM_VALIDATION`** (`a6-r18-pcm-ringtap-final-proposal.json`; `<0,001%` DEV hipótese não medida; ZERO edições em `lib/`), `SUB-14` ABC completo, `SUB-15` 4 grids/ASS, todas as `31` rotas / `23/23` finais limpos verificados ao vivo na VM KTRF C++, **Certificação Semântica Retroativa v2.0.0 A6-R20 (`1.463/1.463` certificados v2.0.0 cobrindo 100% dos `U4+` + `6` STL `U3`, `0` `U4+` sem certificado, `0` `U5` não aplicáveis; `0x407be0` corrigida para `D3D9MonitorTracker::DetectWindowMonitorChange_0x407be0` [`U5 -> U4`]; `0x423700` `SetVolumeDb` reconstruída integralmente e promovida [`U4 -> U5`]; `819` `U5` históricas/infladas rebaixadas honestamente + `15` `SUB-01` opacas `U4 -> U3` + `308` `U4` templated de A6-R19 marcadas `SEMANTIC_REVIEW_PENDING`; `1.073` enfileiradas com REF-IDs exatos para A6-R21; `DIM-6 Confiabilidade das Evidências = PARTIAL`)**, causa raiz frio/quente comprovada (`dummy` quente `558 ms < 624 ms` frio; driver Windows real `+2000 ms` em `Engine::Engine()` nos ciclos `>=2`) e **`37/37` CTests (`0` `assert()` nu, `0` `[SKIP]`) + `28/28` testes Python (incl. `-O`) + `35/35` modelos Release/Debug (`53` `static_assert`s) + `27/27` controles de confiabilidade (`16` mutações negativas + `2` baseline + `9` `CERT-NEG-1..9`) + `98,95%` `U4+` aplicável revisado (`1.420/1.435`) + `14,63%` `U5` estritamente certificado individualmente (`210/1.435`, 100% `INTEGRATION_VERIFIED`)**; conclusão final NÃO declarada; QA humano em GPU real, DPI real do Windows e áudio audível permanece obrigatório (última baseline aprovada por QA humano permanece `A6-R7`).

---

## REQ-006 — Engenharia reversa sistemática, rastreabilidade e validação independente (`L-0093`)

### 1. Origem
- Requisito permanente formalizado pelo proprietário e ChatGPT na autorização de A6 (`L-0093`, `2026-11-25`): nenhum comportamento relevante do Cross Days poderá ser considerado fiel ao original sem evidência estática/binária correspondente e validação independente.

### 2. Descrição e escopo
- Conduzir a engenharia reversa de forma sistemática por módulos (`CrossDays.exe`, `SystemMenu.dll`, `RouteProc.dll`, `CrossDaysENG.exe`, `SysENGMenu.dll`), classes, vtables, estruturas, máquinas de estado, tabelas estáticas e comandos ORS em marcos incrementais (`A6-R0`..`A6-R8`), mantendo pseudocódigo bruto e dumps exclusivamente no ambiente privado `D:\Dev\_research\CrossDays-Laboratory-20261123\`.
- Manter denominadores verificáveis, reproduzíveis e sem dupla contagem de binários idênticos, classificação explícita de funções (jogo, engine, CRT, terceiros, inacessível), escala `U0`..`U5` e **18 métricas independentes** no ledger privado `RE_PROGRESS.json` (sem percentual global arbitrário e sem promoções prematuras a `U4`/`U5`).
- Construir testes diferenciais independentes baseados em contratos derivados das evidências originais (nunca usando a implementação atual do Kotonoha como oráculo de si mesma), confrontando interpretações críticas com o assembly x86.
- Manter protocolo separado para eventual validação dinâmica futura; **nenhuma** execução retail, Frida ou bypass é permitida sem autorização expressa e separada.

---

## Notas permanentes de alinhamento técnico (A3.1 / A5 / A6)

1. **Limites do provider GPK:** o contrato C++17 (`StkPidxFormatConfig`) deve usar estritamente **`16 MiB`** (`maxCompressedIndexBytes`) e **`32 MiB`** (`maxDecodedIndexBytes`), alinhado ao oráculo [inspect_cross_days_index.py](../tools/inspect_cross_days_index.py) (corrigindo a discrepância `32 MiB / 64 MiB` anotada no texto de A3).
2. **Rigor de status:** manter sempre separados `OBSERVADO`, `HIPÓTESE`, `ESPECIFICADO`, `REPRODUZIDO` e `VALIDADO`, e distinguir explicitamente protótipo de menu com dados simulados de menu funcional real integrado ao runtime.
3. **Diferenças pendentes em `RouteProc.dll`:** as diferenças restantes em `.text` entre `REF-DLL-ROUTE-MDF` (`380.928 B`) e `REF-DLL-ROUTE-385K` (`385.024 B`) permanecem abertas para a etapa R5 e devem ser auditadas antes da compilação de `cross-days.ktnroute`.
4. **Papel de `FONTDATA.DAT` pós-`REQ-004`:** não é mais pré-requisito bloqueador para renderização de diálogos narrativos (delegada a `SubtitleScene`/ASS/`libass`), mas continua documentado e preservado como referência técnica do jogo original para eventuais usos auxiliares.
