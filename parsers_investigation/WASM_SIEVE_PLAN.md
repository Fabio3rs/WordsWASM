# Plano: peneira morfológica no WordsWASM

Estado em 2026-12-28: proposta. A parte que cabe em `parsers_investigation` está pronta
em [`sieve/`](sieve/); nada foi alterado no core, no WASM, no npm ou na página.

| Parte | Situação |
|---|---|
| Inferência separada do treino, de JSON e de arquivos | pronta |
| Formato binário e leitor | pronto; `train` já grava nesse formato, sem conversor |
| Lattice a partir de `analyze_line`, com origens | pronto; idêntico ao anterior em 19.469 frases e 2.343 compostos |
| Corte em frases e ordenação (`rank_line`) | pronto |
| Calibração e escolha do modelo | prontas; ver [CRF.md](CRF.md) |
| Mover `sieve/` para a raiz, Embind, TypeScript, página, pacote | a fazer |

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
| Primeira leitura certa, CRF aberto | **83,7%** | **87,4%** |
| Leituras por palavra, sem corte | 3,14 | 2,91 |
| Corte 0,01: leituras / correta mantida / frases intactas | 2,52 / 99,8% / 98,0% | 2,28 / 99,8% / 98,0% |
| Corte 0,03: leituras / correta mantida / frases intactas | 2,17 / 99,0% / 91,3% | 1,99 / 99,2% / 93,6% |
| Corte 0,1: leituras / correta mantida / frases intactas | 1,76 / 97,2% / 79,4% | 1,63 / 98,1% / 85,3% |

Quanto mais o corte reduz, mais frases perdem alguma leitura correta. Por isso o plano
ordena e recolhe, mas não filtra.

Custo, medido no build nativo com 930 frases de Perseus-test:

| Medida | Valor |
|---|---:|
| `analyze_line` | 8,8 µs por palavra |
| `rank_line`: lattice, corte em frases e CRF | 3,9 µs por palavra; 0,22 ms na pior frase |
| Modelo aberto | 261 kB; 204 kB com gzip |
| Carga do modelo | 2,3 ms |
| Para comparação, com gzip: `words_wasm.wasm` / `words-full.wwdb` | 175 kB / 1.258 kB |

Protótipo em WASM, montado numa cópia do projeto com Emscripten 5.0.6 e as mesmas
opções do build de produção (Node 22, mesmas 930 frases):

| Medida | Sem a peneira | Com a peneira | Com a peneira em `-Os` |
|---|---:|---:|---:|
| `words_wasm.wasm` | 599 kB | 703 kB | 687 kB |
| `words_wasm.wasm` com gzip | 175 kB | 213 kB (+37 kB) | 207 kB (+32 kB) |
| Análise e ordenação, por palavra | – | 28 µs | 31 µs |

As 26.392 leituras saíram na mesma ordem e com as mesmas origens do build nativo; a
maior diferença de probabilidade foi 9e-15. A carga do modelo aberto levou menos de 5 ms.
O binding do protótipo é mínimo: o definitivo pode ocupar um pouco mais.

## Hipóteses e crítica

| | Aposta central | Crítica | Veredicto |
|---|---|---|---|
| **A** | Mesmo binário WASM, método novo, modelo em bytes | A versão inicial carregava o modelo com `nlohmann` e `ifstream`: o WASM não tem nenhum dos dois, e JSON e arquivos não são aceitos ali. Com formato binário, passa. Aumenta o `.wasm` de todos | **Mantida após revisão** |
| **B** | Segundo módulo WASM, alimentado pelos documentos JavaScript | Protege quem não usa a peneira, mas precisa converter nomes em texto de volta para enums e repete a libc++ | Reserva, se A passar do limite de tamanho |
| **C** | Reescrever o CRF em TypeScript | Duplica o hashing de 64 bits e todas as features; um desvio degrada o resultado sem gerar erro | Descartada |
| **D** | Acrescentar `probability` aos `hits` do esquema 6 | O esquema rejeita campos novos, e a política de versões exige major e outro esquema | Descartada |
| **E** | Remover as leituras improváveis | Com um corte que reduza de verdade (0,1), apaga leitura correta em 15% a 21% das frases; contraria "preferência pontua, não elimina" | Descartada |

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
| hashing, features, forward-backward, `Model::infer` | `crf::train`, AdaGrad, seleção de palavras funcionais |
| modelo de e para bytes | leitura e gravação de arquivos |
| montagem do lattice e fusão de leituras iguais | propagação, arcos, decodificadores, avaliação |

## Decisões

### 1. Modelo em bytes, sem JSON nem arquivos

O formato segue a ideia do WWDB: assinatura, versão e dados compactos. As chaves são
gravadas como diferenças em *varint*; os pesos, em um byte cada.

```text
"WWCR" 0D 0A 1A 0A | versão | versão das features | key_bits | léxico | temperatura
| nº de fontes | nº de palavras | nº de pesos | (tamanho, bytes)* | (delta da chave, peso i8)*
```

O leitor valida os limites antes de alocar e devolve erro, sem lançar exceção:

```cpp
[[nodiscard]] static std::expected<Model, LoadError>
from_bytes(std::span<const std::byte> bytes);
[[nodiscard]] std::vector<std::byte> to_bytes() const;
```

As fontes do treino viajam dentro do modelo, para a atribuição não se perder. Os testes
rejeitam todo truncamento, o formato JSON antigo, versões diferentes e bytes
sobrando. Em 250 imagens danificadas ao acaso não houve erro de memória em ASan/UBSan;
82 continuavam bem formadas e foram aceitas: o leitor garante segurança, não
integridade. O manifesto publica o SHA-256 de cada arquivo, mas hoje o JavaScript não o
confere. Para o modelo, a página passa a conferir com `crypto.subtle.digest` antes de
chamar `loadSieve`.

### 2. Uma única análise do texto

Quando reconhece um composto como *amata est*, `analyze_line` também devolve as duas
palavras em `independent_tokens`. Por isso o lattice inteiro sai desse resultado:

```cpp
struct RankedReading final {
    double probability{};
    bool compound{};
    std::vector<std::size_t> origins; // into the word's analyses
};

struct RankedWord final {
    std::size_t result{};             // into the results of analyze_line
    std::optional<std::size_t> token; // into its independent_tokens
    std::vector<RankedReading> readings; // best first; empty when unknown
};

[[nodiscard]] std::vector<RankedWord>
rank_line(const words::Database &database, const crf::Model &model,
          std::string_view text, std::span<const words::QueryResult> results);
```

`origins` existe porque análises equivalentes são fundidas em uma leitura só.

### 3. Cortar o texto em frases

O modelo foi treinado frase a frase, e suas features olham até oito palavras para cada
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

Leituras abaixo de 0,03 da melhor ficam atrás de "mostrar *n* leituras improváveis"; as demais
aparecem por ordem de probabilidade. Uma chave liga e desliga a peneira, e o modelo só é
baixado quando ela é ligada. A tela usa "mais provável", nunca "correta": em latim
clássico, a primeira leitura erra em 13% a 16% das palavras.

### 6. Modelo separado do pacote MIT

O modelo deriva de treebanks CC BY-SA 4.0, e o pacote `wordswasm` é MIT. A proposta é um
pacote próprio, com licença, atribuição a LLCT e CIRCSE, versões dos treebanks e SHA-256
do binário. O repositório continua sem modelos nem treebanks.

## Fases

Cada fase termina em um critério verificável; se falhar, para ali.

| Fase | Entrega | Critério de aceite |
|---|---|---|
| **1. Separar** | *Pronta em `parsers_investigation/sieve/`.* Falta mover a pasta para a raiz | Mesmos resultados depois da mudança de lugar |
| **2. Formato e lattice** | *Pronta.* | Cumprido: pesos e avaliação idênticos aos de antes da separação |
| **3. WASM** | `loadSieve` e `analyzeLineRanked` no Embind | Aumento do `.wasm` de até 60 kB com gzip; diferença nativo–WASM abaixo de 1e-6; `analyzeLine` sem mudança |
| **4. Pacote e web** | Tipos TypeScript, chave na página, textos em três idiomas | Testes npm e de tipos; sem o modelo, nenhum download a mais; modelo com SHA-256 errado é recusado; todas as leituras alcançáveis |
| **5. Publicar** | Pacote do modelo e notas de versão | Licença decidida; treino reproduzível a partir dos commits fixados |

**Limite de 60 kB:** é uma escolha minha, cerca de um terço do `.wasm` atual; o protótipo
usou 37 kB. Se passar, a
hipótese B volta à mesa. Pode ser ajustado antes da fase 3.

### Como garantir "sem JSON e sem arquivos"

- `-sFILESYSTEM=0` continua, e `vendor/json` segue fora do build Emscripten.
- Um teste falha se `sieve/` incluir `<filesystem>`, `<fstream>`, `<iostream>` ou
  `nlohmann`. A verificação já existe no CMake de `parsers_investigation`.
- `loadSieve` recebe apenas bytes. Quem baixa ou lê o arquivo é o JavaScript.

### Arquivos existentes que mudam

`CMakeLists.txt`, `wasmsrc/main.cpp`, `wasmsrc/words-engine.mjs`,
`wasmsrc/words-engine.d.mts`, `npm/wordswasm/`, `web/` e os testes WASM. Nada em
`src/` nem em `include/words/`.

## Riscos

| Risco | Tratamento |
|---|---|
| O build nativo não acusa erros de 32 bits: o protótipo revelou duas conversões que não compilavam | Compilar `sieve/` com Emscripten na CI desde o início da fase 3 |
| O modelo aberto erra mais que o local (Perseus-test: 85,5% contra 87,3%; PROIEL: 87,0% contra 93,4%) | O formato aceita qualquer modelo; quem treinar o seu pode carregá-lo |
| O modelo foi treinado com um WWDB específico, e mudanças no dicionário mudam os candidatos | Registrar o `datasetId` do treino no manifesto e reavaliar a cada versão do banco; não bloquear a carga |
| A tabela de pesos ocupa 4 MiB no heap | Aceitar no início; há folga de tempo para uma tabela esparsa, se preciso |
| Probabilidade lida como certeza | Texto da interface e documentação da API |

## Descartes

- **C:** duas implementações das mesmas features divergiriam sem aviso.
- **D:** quebra o contrato do esquema 6.
- **E:** apaga leituras corretas.
- **JSON no WASM:** exigiria `nlohmann` no runtime; no protótipo, era 11 vezes mais lento
  para carregar e tinha mais que o dobro do tamanho com gzip.
- **Modelo de arcos no navegador:** 33 MB e cerca de 200 MB de memória.

## Decisão em aberto

Publicar pesos derivados de treebanks CC BY-SA 4.0 é uma decisão de licença, não de
código. As fases 1 a 4 não dependem dela. A temperatura do modelo aberto foi ajustada
também com Perseus e PROIEL, que não permitem uso comercial; para publicar, convém
refazer esse único número só com CIRCSE-dev.
