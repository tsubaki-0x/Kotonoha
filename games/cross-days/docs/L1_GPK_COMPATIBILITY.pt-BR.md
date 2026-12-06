# L1 — Compatibilidade GPK do Cross Days com o Kotonoha

**Estado (2026-11-23): índices originais decodificados, port ainda não implementado.** O histórico imutável das ações e falhas está no [diário universal](LABORATORY.pt-BR.md). Não divulgar nem copiar conteúdo comercial dos arquivos GPK, MDF ou patches.

## Hipótese inicial e correção

Os 21 GPKs retail do Cross Days têm o mesmo trailer de 32 bytes do School Days HQ (`STKFile0PIDX` + comprimento LE32 + `STKFile0PACKFILE`). Também compartilham os mesmos **5.120 bytes iniciais de uma PE32/.NET auxiliar**, sem que isso implique compatibilidade de script ou gameplay.

O leitor do School Days falhava inicialmente ao usar a **chave XOR do School Days**. Localizamos no `CrossDays.exe` retail a sequência `CIPHERCODE` específica do Cross Days: 16 bytes imediatamente antes da declaração ASCII `[Company]="Overflow"`. A mesma sequência está no `CrossDaysENG.exe` do pacote inglês. Sua leitura é estática, sem executar nenhum dos EXEs.

A chave Cross Days para o índice PIDX é:

```text
56 7C 1B 90 B6 FE 3F DB B6 06 79 EA CC 11 A0 4F
```

Usando XOR repetido sobre a região protegida, LE32 do tamanho de saída e zlib sobre os bytes seguintes, **21/21 índices originais foram decodificados**, e todos têm comprimento descomprimido correto. Também foram decodificados os dois GPKs distribuídos no patch (somente como material de estudo).

## Inventário de entradas retail

| Conjunto | Entradas | Método |
|---|---:|---|
| Todos os 21 GPKs retail | **74.742** | RAW + DFLT |
| `Ini.GPK` | 8 | DFLT |
| `Script.GPK` | 2.031 | DFLT |
| Demais 19 GPKs | 72.703 | RAW |

Os 21 índices retail passaram nas verificações de nomes UTF-16, identificadores de entrada, tamanhos, prefixos embutidos, offsets sem sobreposição, limites de leitura, fim físico imediatamente antes do índice e terminador de índice presente.

A grande maioria dos dados de `Event`, `Movie`, `Voice`, `BGM`, `Se` e `System` é `RAW` (quatro espaços na coluna de magic), ao passo que `Ini` e `Script` usam `DFLT`. A versão interna das entradas retail é `sub=0, version=0, zero=0`. Isso difere de certas variantes existentes no ecossistema e **não deve ser normalizado ou regravado**.

No pacote inglês estudado:
- `Ex01.gpk`: 110 entradas RAW, versão 0/0, com terminador. É um pacote adicional, não integrante dos 21 originais.
- `Ini.gpk`: 8 entradas DFLT, versão 11/1, sem terminador final de índice. O leitor estrito de School Days HQ o rejeitaria pelo terminador ausente; a sonda o aceita somente com uma opção explícita de pesquisa. O `Ini.GPK` original possui terminador e permanece intocado.

Isso não demonstra quais modificações o usuário fez em sua instalação já alterada: apenas descreve a estrutura do ZIP do projeto inglês inspecionado.

## O que já pode ser reutilizado

1. **Formato e framing**: estrutura `PIDX`, criptografia XOR cíclica de 16 bytes, payload zlib, UTF-16LE e estrutura numérica da entrada seguem o mesmo desenho geral observado em `SchoolDaysGpkArchive` / `SchoolDaysGpkIndex`.
2. **Abstrações genéricas**: `AssetProvider`, `Filesystem::LayeredMount`, verificação de caminhos e montagem read-only podem ser aproveitadas sem nomenclatura Cross Days em `lib/`.
3. **Necessário adaptar**: chave específica do jogo e a tabela de **21** GPKs, separadas dos **29** GPKs School Days. Prefira parametrização de um leitor neutro quando testes de regressão mostrarem compatibilidade, sem alterar as versões retail.
4. **Ainda não comprovado**: processamento real dos corpos dos arquivos, interpretação de scripts, VM, vídeo, sincronização de áudio, animações, decisões, opções, route map, saves e replay. O fato de o índice funcionar **não prova** que o port está pronto.

## Reproduzir

```powershell
$tools = 'D:\Dev\_worktrees\cross-days-retail-english-overlay-20261123\games\cross-days\tools'

python "$tools\test_probe_gpk_layout.py" -v
python "$tools\test_inspect_cross_days_index.py" -v

python "$tools\inspect_cross_days_index.py" `
  --retail-dir 'D:\Cross Days - Retail Limpo\Packs' `
  --manifest 'D:\Cross Days - Retail Limpo\RETAIL-MANIFEST.json' `
  --original-exe 'D:\Cross Days - Retail Limpo\CrossDays.exe' `
  --patch-dir 'D:\Dev\_research\CrossDays-English-UI-20261123\english-menu-only\Packs'
```

A sonda de índice só lê o trailer e o índice compactado; não acessa nem extrai os corpos de mídia e roteiro. 14 testes unitários sintéticos passaram (5 antigos + 9 novos).

## Caminho para o overlay universal

`21 GPKs originais (read-only) → adapter/provider com chave Cross Days → Kotonoha VFS → UI.`

`Recursos ingleses de UI externos → overlay de maior prioridade apenas para IDs da interface permitidos.`

O overlay não deve sobrescrever virtualmente o `Script.GPK` completo nem o `Ini.GPK` original; traduções de interface são representadas de forma granular por recursos de apresentação e/ou preferências próprias. O pacote inglês `Ex01.gpk` é uma **fonte para estudo local dos recursos**, não um GPK original e não algo que possa ser incluído em Release pública.

**Próxima investigação:** testar um pequeno número de corpos de entrada de forma limitada/privada, além de usar a análise estática Ghidra para identificar como o runtime escolhe os assets e como separar o menu original de suas imagens. Só então iniciar código do port.