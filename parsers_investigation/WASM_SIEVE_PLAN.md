# Plano: peneira morfológica no WordsWASM

Estado: proposta de 2026-12-28. Nada daqui está implementado no produto.

## Resumo

- **O que entra:** o CRF de [CRF.md](CRF.md) ordena as leituras de cada palavra pelo
  contexto e indica as improváveis. A interface recolhe essas leituras; **nunca as
  apaga**.
- **Onde entra:** uma biblioteca nova, `words_sieve`, e um método novo na API
  JavaScript. `words_core`, o banco WWDB e o esquema 6 do navegador não mudam.
- **O que o WASM recebe:** o modelo como bytes binários, do mesmo jeito que já recebe
  o WWDB. **Sem JSON, sem arquivos e sem `iostream`** no runtime.
- **O que fica fora:** o modelo de arcos (33 MB), o treino e os treebanks.
- **O que decide se segue:** o aumento do `.wasm`, ainda não medido (fase 3), e a
  licença do modelo (fase 5).

## Contexto

| Campo | Conteúdo |
|---|---|
| Objetivo | Reduzir o que a pessoa precisa ler, sem modelo de linguagem |
| Restrições | `words_core` intacto; runtime WASM sem JSON e sem arquivos; esquema 6 fechado; C++23 com GCC 14+ e Clang 19+ |
| Modelo | `open`: treinado só com LLCT e CIRCSE (CC BY-SA 4.0) |
| Sucesso | Leitura correta mais vezes em primeiro lugar, sem perder nenhuma, com o mesmo resultado no nativo e no WASM |
| Suposição | O modelo é opcional: sem ele, nada muda para quem usa o pacote hoje |

### Medidas que sustentam o plano

Qualidade do modelo aberto nos conjuntos de desenvolvimento completos (1.325 e 1.192
frases). "Só frequência" é a
ordenação possível hoje, sem contexto.

| | Perseus-train | PROIEL-dev |
|---|---:|---:|
| Primeira leitura certa, só frequência | 58,7% | 65,6% |
| Primeira leitura certa, CRF aberto | **82,8%** | **86,3%** |
| Leituras por palavra, sem corte | 3,14 | 2,91 |
| Corte 0,001: leituras / correta mantida / frases intactas | 2,40 / 99,4% / 94,5% | 2,19 / 99,4% / 95,6% |
| Corte 0,01: leituras / correta mantida / frases intactas | 1,92 / 97,8% / 83,5% | 1,78 / 98,4% / 88,0% |

Com corte 0,01, cerca de 1 frase em cada 6 a 8 perde alguma leitura correta. Por isso
o plano ordena e recolhe, mas não filtra.

Custo, medido no build nativo com 930 frases de Perseus-test:

| Medida | Valor |
|---|---:|
| `analyze_line` | 9,6 µs por palavra |
| Montar o lattice como hoje, reanalisando o texto | 22,0 µs por palavra |
| Inferência do CRF | 2,8 µs por palavra; 0,15 ms na pior frase |
| Modelo em JSON, com gzip | 456 kB |
| Modelo em binário | 262 kB; 210 kB com gzip |
| Carga do binário | 2,3 ms (JSON: 26 ms) |
| Para comparação, com gzip: `words_wasm.wasm` / `words-full.wwdb` | 232 kB / 1.258 kB |

Tempos em WASM serão diferentes e só entram depois da fase 3.

## Hipóteses e crítica

| | Aposta central | Crítica | Veredicto |
|---|---|---|---|
| **A** | Mesmo binário WASM, método novo, modelo em bytes | A versão inicial carregava o modelo com `nlohmann` e `ifstream`: o WASM não tem nenhum dos dois, e JSON e arquivos não são aceitos ali. Com formato binário, passa. Aumenta o `.wasm` de todos | **Mantida após revisão** |
| **B** | Segundo módulo WASM, alimentado pelos documentos JavaScript | Protege quem não usa a peneira, mas precisa converter nomes em texto de volta para enums e repete a libc++ | Reserva, se A passar do limite de tamanho |
| **C** | Reescrever o CRF em TypeScript | Duplica o hashing de 64 bits e todas as features; um desvio degrada o resultado sem gerar erro | Descartada |
| **D** | Acrescentar `probability` aos `hits` do esquema 6 | O esquema rejeita campos novos, e a política de versões exige major e outro esquema | Descartada |
| **E** | Remover as leituras improváveis | Apaga leitura correta em 12% a 17% das frases; contraria "preferência pontua, não elimina" | Descartada |

## Arquitetura

```text
JavaScript   fetch(modelo) ─ bytes ─┐
                                    ▼
wasmsrc/main.cpp      loadSieve(bytes)   analyzeLineRanked(text)
                                    │              │
words_sieve (novo)    load_model ───┘   lattice ─ CRF ─ probabilidades
                                                   │
words_core (intacto)                      Engine::analyze_line
```

`words_sieve` depende só de `words_core`. O treino, o JSON e os treebanks continuam em
`parsers_investigation`, que passa a usar `words_sieve` em vez de ter uma cópia.

| Vai para `sieve/` | Fica em `parsers_investigation/` |
|---|---|
| hashing, features, forward-backward, `Model::infer` | `Model::train`, AdaGrad, seleção de palavras funcionais |
| leitor binário do modelo | leitor e gravador JSON; conversor JSON → binário |
| montagem do lattice e fusão de leituras iguais | propagação, arcos, decodificadores, avaliação |

## Decisões

### 1. Modelo em bytes, sem JSON nem arquivos

O formato segue a ideia do WWDB: assinatura, versão e dados compactos. As chaves são
gravadas como diferenças em *varint*; os pesos, em um byte cada.

```text
"WWCR" 0D 0A 1A 0A | versão | versão das features | key_bits | léxico
| nº de palavras | nº de pesos | (tamanho, bytes)* | (delta da chave, peso i8)*
```

O leitor valida os limites antes de alocar e devolve erro, sem lançar exceção:

```cpp
enum class LoadError : std::uint8_t {
    truncated, bad_magic, unsupported_version, corrupt
};

[[nodiscard]] std::expected<ModelImage, LoadError>
load_model(std::span<const std::byte> bytes, std::uint32_t feature_version);

// Bounds come before any allocation: each item takes at least one byte.
if (*bits > maximum_key_bits || *lexical > 1U || *words > in.left() ||
    *weights > in.left() / 2U) {
    return std::unexpected{LoadError::corrupt};
}
```

Um protótipo fora do repositório confirmou o formato: pesos e palavras idênticos aos do
JSON, 3.000 truncamentos rejeitados e 400 entradas danificadas sem erro de memória em
ASan/UBSan. Dessas, 45 ainda eram bem formadas e foram aceitas: o leitor garante
segurança, não integridade. O manifesto publica o SHA-256 de cada arquivo, mas hoje o
JavaScript não o confere. Para o modelo, a página passa a conferir com
`crypto.subtle.digest` antes de chamar `loadSieve`.

### 2. Uma única análise do texto

O lattice atual chama `analyze` por palavra e `analyze_text` por par, o que custa mais
que o dobro do próprio `analyze_line`. Isso é desnecessário: quando reconhece um
composto como *amata est*, `analyze_line` também devolve as duas palavras em
`independent_tokens`. Nas 930 frases medidas, o número de palavras coincidiu em todas,
e os 9 compostos traziam as duas partes.

```cpp
struct Reading final {
    crf::Candidate candidate;
    std::vector<std::size_t> origins; // indices into the token's analyses
};

// Uses the results the caller already has; never analyzes text again.
[[nodiscard]] std::vector<std::vector<Reading>>
make_lattice(const Database &database, std::span<const QueryResult> results);
```

`origins` é necessário porque a fusão junta análises equivalentes (32.425 viram 26.536
na amostra) e hoje descarta de onde vieram. A regra de preferência da fusão usa
`candidate_score`, de `parser.cpp`, e precisa ir junto: ela decide qual frequência o
modelo vê.

### 3. Cortar o texto em frases

O modelo foi treinado frase a frase, e suas features olham até três palavras para cada
lado. `words_sieve` corta em `.`, `?` e `!` com um segundo passe de `TextTokenCursor`,
exceto após prenome abreviado (`Cn. Pompeius`). Vírgula, dois-pontos e ponto e vírgula
não cortam.

### 4. API nova, documentos iguais

`analyzeLine` continua idêntico. O método novo devolve os mesmos documentos do esquema
6, sem alteração, e ao lado deles um documento próprio:

```ts
export interface RankedReading {
  /** Probability of this reading in its sentence. */
  probability: number;
  /** Equivalent hits share one reading; indices into the hits below. */
  hits: readonly number[];
}

export interface RankedWord {
  document: number;       // index into documents
  token: number | null;   // index into documents[document].tokens; null: its own hits
  readings: readonly RankedReading[]; // most probable first; empty if unknown
}

export interface RankedAnalysis {
  schema: "whitakers-words.sieve";
  schemaVersion: 1;
  documents: readonly AnalysisDocument[]; // schema 6, unchanged
  words: readonly RankedWord[];
}

// WordsAnalysisEngine gains:
loadSieve(modelBytes: Uint8Array | ArrayBuffer): void;
analyzeLineRanked(text: string, options?: {twoWords?: boolean}): RankedAnalysis;
```

- As probabilidades das leituras de uma palavra somam 1. Se *amata est* é composto, a
  leitura composta aponta para o documento (`token: null`), e as leituras isoladas,
  para `tokens`; a soma vale para o conjunto.
- Os índices precisam seguir a ordem final dos `hits`, que `canonicalize_hits` ordena e
  deduplica. A ligação é feita por `order_key`, no mesmo passo em C++.
- `filters` não é aceito na primeira versão: filtraria `hits` e invalidaria os índices.
- Banco `search` ou modelo ausente geram erro claro, como em `analyzeLine`.

Os dados atravessam por `value_object` do Embind, como hoje.

### 5. Interface: recolher, não esconder

Leituras abaixo de 0,01 ficam atrás de "mostrar *n* leituras improváveis"; as demais
aparecem por ordem de probabilidade. Uma chave liga e desliga a peneira, e o modelo só é
baixado quando ela é ligada. A tela usa "mais provável", nunca "correta": em latim
clássico, a primeira leitura erra em 14% a 17% das palavras.

### 6. Modelo separado do pacote MIT

O modelo deriva de treebanks CC BY-SA 4.0, e o pacote `wordswasm` é MIT. A proposta é um
pacote próprio, com licença, atribuição a LLCT e CIRCSE, versões dos treebanks e SHA-256
do binário. O repositório continua sem modelos nem treebanks.

## Fases

Cada fase termina em um critério verificável; se falhar, para ali.

| Fase | Entrega | Critério de aceite |
|---|---|---|
| **1. Separar** | Criar `sieve/`; `parsers_investigation` passa a usá-la | Mesmos resultados de antes: corpus sem modelo idêntico, probabilidades idênticas nos *dev sets*, testes em Clang, GCC 14 e ASan |
| **2. Formato e lattice** | Leitor binário, `parsers_crf export`, `make_lattice` | Binário e JSON com probabilidades idênticas; lattice igual ao atual em todas as frases dos *dev sets*, ou diferenças explicadas; fuzzing do leitor |
| **3. WASM** | `loadSieve` e `analyzeLineRanked` no Embind | Aumento do `.wasm` de até 60 kB com gzip; diferença nativo–WASM abaixo de 1e-6; `analyzeLine` sem mudança |
| **4. Pacote e web** | Tipos TypeScript, chave na página, textos em três idiomas | Testes npm e de tipos; sem o modelo, nenhum download a mais; modelo com SHA-256 errado é recusado; todas as leituras alcançáveis |
| **5. Publicar** | Pacote do modelo e notas de versão | Licença decidida; treino reproduzível a partir dos commits fixados |

**Limite de 60 kB:** é uma escolha minha, cerca de 25% do `.wasm` atual. Se passar, a
hipótese B volta à mesa. Pode ser ajustado antes da fase 3.

### Como garantir "sem JSON e sem arquivos"

- `-sFILESYSTEM=0` continua, e `vendor/json` segue fora do build Emscripten.
- Um teste falha se `sieve/` incluir `<filesystem>`, `<fstream>`, `<iostream>` ou
  `nlohmann`. Hoje `lattice_crf.hpp` inclui `<filesystem>`, e `lattice_crf.cpp` inclui
  `<fstream>` e `nlohmann`; a fase 1 retira os três.
- `loadSieve` recebe apenas bytes. Quem baixa ou lê o arquivo é o JavaScript.

### Arquivos existentes que mudam

`CMakeLists.txt`, `wasmsrc/main.cpp`, `wasmsrc/words-engine.mjs`,
`wasmsrc/words-engine.d.mts`, `npm/wordswasm/`, `web/` e os testes WASM. Nada em
`src/` nem em `include/words/`.

## Riscos

| Risco | Tratamento |
|---|---|
| O tamanho do `.wasm` não foi medido: o `emcc` local é o 3.1.6, antigo demais para o projeto | Medir na fase 3 com o emsdk da CI, antes de tocar em npm ou web |
| O modelo aberto erra mais que o local (Perseus-test: 85,1% contra 86,7%; PROIEL: 86,2% contra 93,2%) | O formato aceita qualquer modelo; quem treinar o seu pode carregá-lo |
| O modelo foi treinado com um WWDB específico, e mudanças no dicionário mudam os candidatos | Registrar o `datasetId` do treino no manifesto e reavaliar a cada versão do banco; não bloquear a carga |
| A tabela de pesos ocupa 4 MiB no heap | Aceitar no início; há folga de tempo para uma tabela esparsa, se preciso |
| Probabilidade lida como certeza | Texto da interface e documentação da API |

## Descartes

- **C:** duas implementações das mesmas features divergiriam sem aviso.
- **D:** quebra o contrato do esquema 6.
- **E:** apaga leituras corretas.
- **JSON no WASM:** exigiria `nlohmann` e arquivos no runtime; 11 vezes mais lento para
  carregar e mais que o dobro do tamanho com gzip.
- **Modelo de arcos no navegador:** 33 MB e cerca de 200 MB de memória.

## Decisão em aberto

Publicar pesos derivados de treebanks CC BY-SA 4.0 é uma decisão de licença, não de
código. As fases 1 a 4 não dependem dela.
