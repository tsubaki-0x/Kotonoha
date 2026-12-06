# Cross Days — Especificação Display Options

**Status:** implementado na worktree privada; validação Release direcionada aprovada; QA em monitor físico continua pendente. **Baseline:** `feature/cross-days-retail-english-overlay-20261123` @ `d5b13a6429fa4064c7214a8149b40d3c2a992ba8`.

## Aditivo de implementação — 2026-12-02 (autoritativo sobre trechos de planejamento conflitantes abaixo)

O design aprovado pelo proprietário em L-0181/L-0182 está implementado em `games/cross-days/`. As seções antigas abaixo permanecem como histórico de pesquisa; em caso de conflito, este aditivo define o contrato atual.

- **Entrada e transição:** o ID19 do CMAP Options retail continua sendo a entrada. `InteractiveScreen::SomCon` permanece apenas como slot de compatibilidade/navegação, preservando animação original de abrir/fechar, destino de retorno e rota Ctrl+E/`bar.somcon`. O título visível da página e o rótulo da entrada usam Display Options. Nenhum controle de hardware SomCon é renderizado; o legado `[MoveSom]` permanece fora desta página.
- **Arte Cross Days:** a página usa derivados privados da moldura/chips/popup SomCon retail, não a arte do School Days. Overlay externo (`L-0186` refinado): `DISPLAY.PNG` (800×450, seção superior aberta estilo `OPTION.PNG` + subpainel inferior `SOMCON_SET` + régua de rodapé), `DISPLAY_CHIP.PNG` (752×276, cantos transparentes, chevrons embutidos, linhas popup `440×22`, botões `100×28`, fator ativo em gradiente carmesim e hover vermelho `CLOSE` em `(649,1,102,34)`), `DISPLAY_POPUP.PNG` (800×450, logo/tagline completos + linha tracejada branca `y=332`). O `SYSBASE.PNG` retail continua como fundo. Nenhum GPK retail é modificado. O overlay fica em `games/cross-days/game-assets/display-options/System/OPTION/` e o CMake o copia para junto do executável Windows.
- **CMAPs:** mapas da página `DISPLAY.CMAP` (800×600), `DISPLAY_WIDE.CMAP` (800×450), `DISPLAY_WIDE_NOTE.CMAP` (1024×576), `DISPLAY_WIDE_FULL.CMAP` (1280×720); os mapas do popup têm as mesmas quatro grades. IDs da página: 1–17 (resolução, Resizable, VSync, Upscaler, Shader preset, sete fatores, DEFAULT, APPLY, CLOSE); IDs do popup: 1–7 linhas, 8 Previous, 9 Next, 10 Close. O ID19 não é reutilizado nos mapas novos. Os testes verificam todos os IDs nos oito mapas.
- **Controles reais:** Resolution / Refresh rate; Resizable ON/OFF; VSync ON/OFF; Upscaler; 15 presets built-in; fatores 1x, 1.5x, 2x, 2.5x, 3x, 3.5x e 4x; DEFAULT; APPLY; CLOSE. O filtro de capacidade usa `Upscaler::supports/resolve`. Não há Custom GLSL, Browse, seletor de monitor, linha/troca de renderer, controle de modo de janela ou render scale. Window/Full e STANDARD/WIDE existentes continuam na tela Options principal.
- **Semântica transacional:** os controles editam um draft. CLOSE descarta alterações não aplicadas. APPLY de alterações sem geometria aplica ao Engine e grava o perfil imediatamente; se a gravação falhar, os valores live são revertidos. APPLY que altera geometria usa `Engine::applySettings(..., false)` como prévia e abre confirmação Keep/Revert de 15 segundos. Somente Keep grava o perfil; timeout, Revert ou fechar a confirmação restaura o snapshot. Se o rollback falhar, o modal permanece disponível para nova tentativa e Keep fica desabilitado, sem alegar sucesso. A disponibilidade exata de display/modo é revalidada no commit; display removido ou modo exclusive obsoleto é rejeitado, nunca substituído silenciosamente.
- **Persistência:** o perfil isolado `kotonoha-display-settings.json` torna-se autoritativo quando carregado/confirmado. Config.DAT `FullScreen` legado é somente fallback de primeira execução e não sobrescreve perfil aceito no restart. O overlay bundled é salvo como entrada nomeada `cross-days-display-options`, preservando seu caminho na serialização de EngineSettings. Os controles Window/Full legados atualizam o perfil quando ele já é autoritativo. Alt+Enter é separado: alterna fullscreen Exclusive exato (ou Windowed), enquanto Config.DAT FullScreen continua usando o caminho retail Borderless.
- **Validação (`L-0186`, 2026-12-05):** build Release serial completa de todos os targets em `build-a6r23-cross-days` concluída com exit `0` (sem erro de `Fonts`). CTest Release integral passou **41/41 (100%)** em `135,58 s`, incluindo `A5UiFidelityTests`, `A5FullParityTests`, `A5LayeredAndUiAudioTests`, `M5EIntegratedE2ETests` e `DebugAppletsTests`. Pacote privado jogável montado em `D:\Dev\_research\CrossDays-Laboratory-20261123\qa-build-display-options-a6r25\` com `Run-CrossDays-OpenGL-QA.bat` (habilita MPV + 15 presets de shader no Windows) e `Run-CrossDays-D3D11-QA.bat`, ambos validados por smoke isolado (`RC=0`). Os testes SDL dummy não enumeram monitor físico; lista real de resoluções, troca exclusive/Keep/Revert live e hotplug continuam exigindo QA humano no Windows.
- **Restrições mantidas:** nenhuma alteração em `lib/`, School Days, Android, dev/hybrid/PR #95, GPK retail, saves pessoais ou EXE retail; sem commit, push ou PR. A arte nova permanece privada e ignorada pela regra `game-assets/*`; não foi staged nem é um pacote distribuível de assets comerciais.

## 1. Escopo e decisões fixas

- Adicionar a entrada DISPLAY à tela Options retail existente e abrir `OptionsSubpage::Display` dentro dela; não criar nova tela de primeiro nível nem alterar `returnScreen_`.
- Preservar `OPTION.PNG`, `OPTION_CHIP.PNG`, todos os CMAPs retail e IDs 1–50. IDs 1–6 volume +/-; 7–18 opções gerais; 19 SomCon reservado/compatibilidade apenas; 20 Close; 21–50 níveis de volume. Não implementar SomCon nem reutilizar ID19.
- Renderer informativo/read-only na v1. Sem troca live e sem importar pending-restart de outras worktrees.
- Novos assets, se aprovados futuramente, ficam no overlay externo `games/cross-days/game-assets/`. Não alterar GPK retail nem incluir assets comerciais.
- Separar: grade lógica legacy STANDARD/WIDE; monitor físico/modo/resolução/Hz; renderer/renderScale/upscaler internos.

## 2. Tela retail e evidências geométricas

Fluxo de produção: `CrossDaysGameRuntime::BuildCurrentScreenPlan` → `CrossDaysUiRenderPlans::BuildOptionPlan`, com `SYSBASE.PNG`, `OPTION.PNG`, `OPTION_CHIP.PNG` e CMAP por grade (`CrossDaysGameRuntime.cpp:3670-3762`; `CrossDaysUiRenderPlans.cpp:902-1006`; `CrossDaysUiSurfaceResolver.cpp:181-215`). `LoadRetailCmaps` pré-carrega `OPTION/OPTION` (`CrossDaysGameRuntime.cpp:197-215`). Não estender `CrossDaysEnglishUiPrototype` M3B (`CrossDaysM3BTests.cpp:73`; `CrossDaysScenePrototype.cpp:264`).

Consulte [o inventário completo dos bounds CMAP 1-50](DISPLAY-OPTIONS-CMAP-INVENTORY.md). Ele registra os 50 bounds exatos dos quatro mapas. `OPTION.CMAP` 4:3 foi extraído em modo somente leitura de `System.GPK` retail: raster 800x600, 480.000 bytes de regiões mais cabeçalho de 8 bytes. As três variantes wide continuam com origem independente em `a5b1-ui-specs.json`. O runtime seleciona o mapa sem sufixo para STANDARD 800x600.

A captura `a5-full-parity-visual-qa/02-options-idle.png` mede 1280x720. Bounds de texto: OPTIONS x=23..157,y=33..55; CLOSE x=1173..1256,y=37..53; separador x=1114..1115; bordas da faixa do cabeçalho y=15..16 e 73..74. Hitbox WIDE_FULL ID20 Close `(1117,18,163,54)`; hitbox STANDARD extraída ID20 `(698,86,102,34)`. A posição proposta DISPLAY `(636,44)` aplica-se somente à captura 1280x720 inspecionada e não é coordenada 4:3. Usar hit-test de extensão independente (ID interno 51 ou retângulo separado); nunca alterar IDs 1-50 nem sobrepor o retângulo ID20 do mapa ativo. A geometria CMAP 4:3 agora é conhecida, mas a posição visual do cabeçalho/glifos continua sem validação porque não foi encontrada captura Options genuína 800x600.

`CrossDaysUiLayout.hpp:13-46`: canvas autorado 800×450; STANDARD 800×600 escala 1/offset Y 75; 800×450 escala 1; 1024×576 escala 1,28; 1280×720 escala 1,6. Menus/CMAPs usam mapeamento full-width 800×600; imagem nativa 16:9 da cena é ajustada verticalmente separadamente em STANDARD (`CrossDaysGameRuntime.cpp:43-64`). Ordem do resolver: sufixo selecionado, WIDE_FULL, WIDE, sem sufixo (`CrossDaysUiSurfaceResolver.cpp:181-214`). Options atual usa mouse/CMAP, ESC e botão direito para voltar; não há foco direcional nem mapeamento gamepad (`CrossDaysGameRuntime.cpp:3408-3505,3527-3579`). Adicionar foco determinístico, setas/D-pad, Enter/A, Escape/B, mouse e hover à subpágina. Dispatch retail atual: `CrossDaysGameRuntime.cpp:2630-2755`.

## 3. Wireframe proposto

Coordenadas apenas de design no canvas lógico 800×450 (não são hitboxes retail):

```text
┌──────────────────────────────────────────────────────────────────────┐
│ OPTIONS                         DISPLAY                    CLOSE      │
├──────────────────────────────────────────────────────────────────────┤
│ DISPLAY OPTIONS                                                     │
│  DISPLAY                                      RENDERING              │
│  Window mode       [ Windowed ▾ ]              Active renderer       │
│  Monitor           [ Display 1 ▾ ]             [ Direct3D 11 ]       │
│  Resolution        [ 1920 × 1080 ▾ ]            Renderer changes     │
│  Refresh rate      [ 60 Hz ▾ ]                 require restart      │
│  VSync             [ ON / OFF ]                                      │
│                                                Upscaler [ Auto ▾ ]   │
│                                                Factor [ 1.0× ── ]    │
│                                                Render scale [100%]   │
│                 [ APPLY ]   [ CANCEL ]   [ BACK ]                    │
└──────────────────────────────────────────────────────────────────────┘
```

Moldura proposta x=40..760,y=58..414; colunas x=64..382 e 414..736; passo de linha 38–42 px lógicos; rodapé y=390..426. Validar áreas seguras superior/inferior de STANDARD antes de congelar posições.

## 4. Controles e filtro por capacidade

| Controle | Valores / regras |
|---|---|
| Window mode | Windowed, Borderless, Exclusive Fullscreen, somente se suportados pelo backend SDL/janela atual. |
| Monitor | Displays SDL conectados, rótulos começando em 1; índice interno zero-based. Reenumerar ao abrir e no Apply. Rejeitar display removido. Trocar monitor redefine tupla fullscreen para modo desktop do novo monitor. |
| Resolução física | Usar `DisplayModeCatalog::Enumerate(display)`. Windowed altera width/height físicos da janela; Exclusive seleciona dimensões/Hz fullscreen suportados; Borderless mostra desktop read-only. Escolher modo não-desktop em Borderless deve mudar draft explicitamente para Exclusive e informar na UI. |
| Refresh | Taxas associadas ao modo selecionado. Selecionável somente em Exclusive; Windowed/Borderless mostram Hz atual/desktop como informação. Nunca inventar modo. |
| VSync | ON/OFF via Engine; desabilitar com justificativa se backend não puder consultar/aplicar. |
| Renderer | Nome SDL ativo + resumo de capacidades; read-only na v1. |
| Upscaler | Mostrar somente backends com `supports()` true. Módulo ativo: None/Linear/Auto sempre; MPV apenas OpenGL + contexto GL atual; MetalFX apenas Metal + framework compilado + probe de dispositivo/textura bem-sucedido. Feature OFF: somente None/Linear/Auto. |
| Factor | 1,0×–4,0×; 1,0 desativa upscaling. |
| Render scale | Avançado 0,25–1,0; target interno apenas, não resolução física nem STANDARD/WIDE. |

Estados: normal, hover/foco, pressionado/ativo, desabilitado/indisponível (com motivo), alterado no draft e aguardando confirmação. Labels via `CrossDaysUiCatalog`; EN completa, pt-BR/ES parciais, JA fallback EN (`CrossDaysUiCatalog.cpp:7-72,81-90`).

## 5. Contratos Engine, Config.DAT e persistência

`EngineSettings`: width/height físicos 1280×720; display 0; Windowed no desktop (Borderless mobile); tupla fullscreen 0/0; refresh 0; resizable/VSync true; renderScale 1; renderer vazio; upscaler Auto/Anime4K/fator 1/sem shaders (`Settings.hpp:10-46`). Leitura JSON v1 e validação: `Settings.cpp:52-80,88-209`; save reconstrói objeto com campos conhecidos (`:238-320`), portanto campos JSON desconhecidos não são preservados automaticamente. Extensões precisam de política explícita de merge/versão.

`DisplayModeCatalog.cpp:17-20,25-68` filtra dimensões/Hz inválidos, remove duplicatas width/height com diferença de refresh abaixo de 0,02 Hz, normaliza 29/59/119 Windows para frações NTSC e ordena área/width/height/Hz em ordem decrescente. Windows usa DEVMODE 32-bit do HMONITOR selecionado (`:126-155`), com fallback modos fullscreen SDL + desktop (`:158-172`). `Select` altera tamanho da janela em Windowed; modo diferente do desktop em Borderless promove para Exclusive; armazena tupla fullscreen/Hz (`:97-117`). Índices podem mudar após hotplug/reordenação; não são IDs estáveis de hardware.

`Engine::applyWindowSettings` aplica display, fullscreen, geometria/resizable e VSync (`Engine.cpp:327-420`); valida display, resolve modo Exclusive suportado mais próximo, sai/entra em fullscreen ao mudar geometria e chama SDL VSync get/set. `Engine::applySettings` valida e rejeita renderer/upscaler incompatível antes de mutar (`:423-432`); aplica janela/VSync/upscaler/áudio e save opcional (`:440-461`); em exceção restaura settings anteriores e tenta rollback nativo/upscaler/áudio (`:462-476`). Estado nativo pode mudar parcialmente antes da falha; rollback também pode falhar. Não existe Keep/Revert temporizado.

`CrossDaysGameRuntime::init` carrega Config.DAT e mapeia `WindowWidth/WindowHeight` legacy para `activeRes_` lógico (`CrossDaysGameRuntime.cpp:315-331`); mapeamento em `CrossDaysUiLayout.hpp:13-46`. Isso não é `EngineSettings.width/height` físico.

**Mapeamento FullScreen legacy comprovado:** A Engine carrega o JSON de settings antes de `runtime.init` (`Engine.cpp:199-224,295-296`). Se Config.DAT existe, o runtime aplica seu booleano `FullScreen` (`CrossDaysGameRuntime.cpp:315-365`). Retail `0x4079e0.c:27-56` define estilo popup/visible `0x90000000`, posiciona a janela no retângulo do monitor selecionado e usa `HWND_TOPMOST` quando a flag é verdadeira; falso restaura o estilo decorado `0x90ca0000` (`0x402450.c:21-28`). Isso é fullscreen desktop/borderless, não troca de modo exclusivo de display. O port mapeia `FullScreen=1` para `WindowMode::Borderless` e `0` para `Windowed`; o booleano legacy não pode solicitar Exclusive. Um futuro perfil display versionado explícito poderá selecionar Exclusive separadamente, mas deverá ter precedência claramente definida sobre o booleano legacy.

`OptionsToConfigDat` cria o mapa de atualizações com os pares chave/valor retail conhecidos (`CrossDaysUiModels.cpp:151-182`). `SaveConfigDatAtomic` agora carrega o mapa Config.DAT parseado existente, aplica as atualizações sobre ele e grava atomicamente o resultado mesclado (`CrossDaysPersistence.cpp:947-980`); `LoadConfigDat` rejeita falhas de diretório/inspeção/leitura/parse em vez de tratar o arquivo como vazio (`:923-960`). Assim, pares chave/valor desconhecidos, bem formados e sem duplicidade sobrevivem. Limitação: o codec canoniza o mapa parseado; comentários, linhas raw malformadas/desconhecidas, chaves duplicadas e valores com aspas/quebras de linha internas não são preservados sem perda (`CrossDaysPersistenceCodec.cpp:442-484`). Não inventar chaves retail para monitor/Hz/VSync/renderer/upscaler.

Cross Days define `persistSettings=false` (`main.cpp:128-131`). Somente DEV com `--config` explícito define `configDir/kotonoha-dev-settings.json` (`main.cpp:200-205`); DIST não tem caminho Engine settings e `settingsPath` vazio torna `Engine::saveSettings` no-op (`Engine.cpp:497-500`). Config.DAT fica no diretório config Cross Days separado. A feature precisa de caminho explícito para perfil display versionado em AMBAS DEV/DIST, separado de Config.DAT e Save; manter `--documents`/`--config` isolados nos testes.

Renderer é startup-only: Cross Days aceita `--renderer`/`--software` (`main.cpp:172-181`); Engine aplica override e cria renderer SDL (`Engine.cpp:222-224,256-262`); apply live rejeita troca (`:423-427`). Suporte upscaler: None/Linear/Auto sempre; MPV exige OpenGL/contexto atual; MetalFX exige Metal exato, framework compilado e probe (`Upscaler.cpp:267-291`; `MPVCompatibleUpscaler.cpp:1113-1117`; `MetalFXUpscaler.mm:340-356,557-560`; `lib/CMakeLists.txt:391-403`). Auto→MetalFX em Metal suportado, MPV em OpenGL, Linear nos demais. Feature OFF: None/Linear/Auto (`Upscaler.cpp:628-660`). Factor 1 desativa, faixa 1–4 (`:153-156,209-215`). Startup pode substituir backend incompatível por Auto (`Engine.cpp:265-271`); apply live rejeita (`:428-432`).

## 6. Contrato APPLY / CANCEL / BACK

Manter quatro snapshots: live na abertura, draft editável, perfil persistido e snapshot conhecido-bom para rollback. Editar altera apenas draft; nenhuma mudança de SO até Apply.

- **APPLY:** validar display/modo/backend ainda disponíveis; aplicar campos live suportados como operação única. Para modo/display/resolução, mostrar Keep/Revert por 10–15 s. Keep persiste perfil atomicamente. Revert/timeout restaura snapshot live e não persiste. Em falha, mostrar erro e tentar rollback; nunca afirmar sucesso se rollback falhar. VSync/renderScale/upscaler podem compartilhar transação. Renderer não muda.
- **CANCEL:** descartar draft e voltar a Options; não há rollback live porque nada foi aplicado. Não persistir.
- **BACK/ESC/botão direito/B:** se draft dirty, perguntar Discard changes? Sim descarta; Não permanece. Se limpo, retorna direto. Close da Options mantém destino Title/Playing.
- **Falha rollback/hot-unplug:** reportar erro exato; usar modo desktop/atual seguro somente se Engine conseguir estabelecê-lo; nunca persistir alvo que falhou.

`SettingsMenu` genérico é apenas referência: cria draft (`SettingsMenu.cpp:53-73`), mas áudio/velocidade VN são live e close persiste áudio (`:75-115,212-216`). Cross Days não chama `Engine::openSettings`; não reutilizar UI genérica.

## 7. Navegação e localização

Fluxo: Options (Title/Playing) → DISPLAY → subpágina Display → Apply/confirmação ou Cancel/Back → Options → Close original → Title/Playing. Nunca alterar `returnScreen_`. Ordem de foco: Window mode, Monitor, Resolution, Refresh, VSync, Renderer info (pular se read-only), Upscaler, Factor, Render scale, Apply, Cancel, Back. Suportar mouse/hover, setas/D-pad, Enter/A, Escape/B. Linhas desabilitadas continuam visíveis com motivo, mas são puladas pelo foco. Adicionar labels EN/pt-BR/ES e fallback JA e erros localizados; nunca cobrir textos, sprites, créditos ou safe zones retail.

## 8. Etapas futuras (exigem aprovação separada)

1. Perfil versionado em path explícito DEV/DIST; merge de chaves Config.DAT desconhecidas; corrigir precedência Borderless e testar.
2. Adapter Engine para capacidades, enumeração, validação, apply/rollback seguro e Keep/Revert; sem troca de renderer.
3. Estado subpágina Options e hit-test aditivo; preservar IDs/assets; foco de teclado/controle e localização.
4. Desenho retail-style e estados visuais usando somente overlay externo.
5. Hardening de hotplug, modos/upscalers indisponíveis, rollback e persistência DEV/DIST.
6. Seleção de renderer somente após transação segura de restart: persistir candidato, verificar no startup, timeout/fallback conhecido-bom e restaurar perfil se falhar. Fora da v1.

## 9. Testes e critérios de aceitação

- Quatro rotas de layout retail; bounds/ações exatos dos IDs 1-50 preservados; ID19 intacto; hit-test Display separado; os bounds dos quatro mapas devem corresponder às tabelas extraídas/inventariadas; a paridade visual do cabeçalho 4:3 ainda exige captura genuína 800x600.
- Navegação/retorno em Title e Playing; mouse, hover, setas/D-pad, Enter/A, Escape/B; foco determinístico.
- Paridade imagem/hover retail; estados normal/hover/pressed/disabled/draft; labels localizadas cabem em safe zones.
- Semântica física Windowed/Borderless/Exclusive; Borderless desktop; modo não-desktop promove draft explicitamente a Exclusive.
- Múltiplos monitores, unplug/reordenação e modo removido antes do Apply; não persistir índice stale como ID estável.
- VSync ON/OFF ou motivo desabilitado; renderScale 0,25/1; factor 1/4; filtrar upscaler incompatível; Auto resolve corretamente.
- Falha validação, mutação nativa parcial, rollback falho, Keep, Revert e timeout; nunca persistir configuração falha.
- Cancel/Back descartam draft; prompt somente dirty; sem vazamento live antes de Apply.
- Config.DAT `FullScreen=1` restaura Borderless desktop fullscreen; `0` restaura Windowed; pares chave/valor desconhecidos bem formados sobrevivem ao merge; arquivos malformados falham sem sobrescrita; sem chaves display inventadas.
- DEV e DIST carregam/salvam perfil versionado por paths isolados explícitos; testes `--documents`/`--config` isolados.
- Renderer read-only até transação segura de restart ser revisada separadamente.

## 10. Verificação e limitação aberta

Planejamento somente-leitura; sem edição de fonte, build, teste, EXE/instalador retail, Frida, acesso a saves, alteração GPK, Android, School Days, troca branch, commit, push ou PR. Evidências A6-R24 já registradas: CTest 41/41, integração A6-R21 87/87, smokes OpenGL/D3D11 exit 0, pacote privado 71 arquivos, integridade GPK 21/21. Isso não equivale a QA humano; QA humano continua pendente.

A extração `OPTION.CMAP` foi concluída e está documentada no inventário, incluindo SHA-256 da fonte e dimensões brutas. Limitação visual restante: as capturas Options candidatas examinadas (`a4m3-visual-qa/ui_options_en.bmp`, `a4m5-visual-qa/m5e_05_options.bmp`) medem ambas 1280x720; `OPTION.PNG` mede 800x450. Não há captura Options genuína 800x600 disponível, portanto o posicionamento visual do cabeçalho/glifos 4:3 e a inserção exata de DISPLAY devem permanecer provisórios. A hitbox Close 4:3 é exata: ID20 `(698,86,102,34)`.
