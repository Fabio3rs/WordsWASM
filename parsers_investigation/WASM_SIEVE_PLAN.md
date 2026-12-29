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
| Rede neural opcional ao lado do CRF | pronta; ver [CRF.md](CRF.md) |
| Protótipo em WASM, numa cópia do projeto | medido |
| Página de teste ligada aos `hits` do esquema 6 | pronta em [browser/](browser/README.md) |
| Sair de `parsers_investigation`: Embind, TypeScript, página, pacote | espera as condições de [Quando sair daqui](#quando-sair-daqui) |

## Resumo

- **O que entra:** o CRF de [CRF.md](CRF.md) ordena as leituras de cada palavra pelo
  contexto e indica as improváveis. A interface recolhe essas leituras; **nunca as
  apaga**.
- **Onde entra:** uma biblioteca nova, `words_sieve`, e um método novo na API
  JavaScript. `words_core`, o banco WWDB e o esquema 6 do navegador não mudam.
- **O que o WASM recebe:** o modelo como bytes binários, do mesmo jeito que já recebe
  o WWDB. **Sem JSON, sem arquivos e sem `iostream`** no runtime.
- **O que fica fora:** o modelo de arcos (33 MB), o treino e os treebanks.
- **O que decide se segue:** as condições de [Quando sair daqui](#quando-sair-daqui). O
  aumento do `.wasm` foi medido e cabe no limite.

## Contexto

| Campo | Conteúdo |
|---|---|
| Objetivo | Reduzir o que a pessoa precisa ler, sem modelo de linguagem |
| Restrições | `words_core` intacto; runtime WASM sem JSON e sem arquivos; esquema 6 fechado; C++23 com GCC 14+ e Clang 19+ |
| Modelo | Não comercial: treinado com PROIEL, ITTB e UDante, nesta ordem; distribuído à parte |
| Sucesso | Leitura correta mais vezes em primeiro lugar, sem perder nenhuma, com o mesmo resultado no nativo e no WASM |
| Suposição | O modelo é opcional: sem ele, nada muda para quem usa o pacote hoje |

### Medidas que sustentam o plano

Qualidade do modelo não comercial nos conjuntos de desenvolvimento completos (1.325 e 1.192
frases). "Só frequência" é a
ordenação possível hoje, sem contexto.

| | Perseus-train | PROIEL-dev |
|---|---:|---:|
| Primeira leitura certa, só frequência | 58,7% | 65,6% |
| Primeira leitura certa, CRF | **87,4%** | **93,5%** |
| Leituras por palavra, sem corte | 3,14 | 2,91 |
| Corte 0,01: leituras / correta mantida / frases intactas | 2,06 / 99,5% / 95,5% | 1,81 / 99,9% / 99,3% |
| Corte 0,03: leituras / correta mantida / frases intactas | 1,78 / 98,9% / 90,5% | 1,57 / 99,7% / 97,4% |
| Corte 0,1: leituras / correta mantida / frases intactas | 1,50 / 97,4% / 79,0% | 1,35 / 99,2% / 93,2% |

Quanto mais o corte reduz, mais frases perdem alguma leitura correta. Por isso o plano
ordena e recolhe, mas não filtra.

Custo, medido no build nativo com 930 frases de Perseus-test:

| Medida | Valor |
|---|---:|
| `analyze_line` | 8,8 µs por palavra |
| `rank_line`: lattice, corte em frases e CRF | 3,9 µs por palavra; 0,22 ms na pior frase |
| Modelo não comercial | 735 kB; 517 kB com gzip |
| Para comparação, com gzip: `words_wasm.wasm` / `words-full.wwdb` | 175 kB / 1.258 kB |

Protótipo em WASM, montado numa cópia do projeto com Emscripten 5.0.6 e as mesmas
opções do build de produção (Node 22, mesmas 930 frases):

| Medida | Sem a peneira | Com a peneira | Com a peneira em `-Os` |
|---|---:|---:|---:|
| `words_wasm.wasm` | 599 kB | 706 kB | 687 kB* |
| `words_wasm.wasm` com gzip | 175 kB | 213 kB (+38 kB) | 207 kB (+32 kB)* |
| Análise e ordenação, por palavra | – | 27 µs | 31 µs* |

\* Medido antes das features de regência.

As 26.392 leituras saíram na mesma ordem e com as mesmas origens do build nativo; a
maior diferença de probabilidade foi 9e-15. A carga do modelo levou de 5 a 17 ms.
Com a rede neural de [CRF.md](CRF.md), medida do mesmo jeito:

| Medida | Só CRF | CRF + rede | CRF + rede, com SIMD |
|---|---:|---:|---:|
| `words_wasm.wasm` com gzip, sobre o atual | +38 kB | +57 kB | +58 kB |
| Análise e ordenação, por palavra | 25 µs | 85 µs | 51 µs |
| Modelos a baixar, com gzip | 517 kB | 719 kB | 719 kB |

O resultado também é igual ao nativo. SIMD (`-msimd128`) ainda não é usado pelo projeto.

O binding dessa medida era mínimo. O de [browser/](browser/README.md), já ligado aos
`hits`, leva o aumento a 61 kB com a rede, 1 kB acima do limite. Ele também carrega a
classe original, que o definitivo não teria em dobro. Da chamada em JavaScript à cópia
dos objetos, a análise simples leva cerca de 130 µs por palavra; com o CRF, 150; com a
rede, 215.

## Hipóteses e crítica

| | Aposta central | Crítica | Veredicto |
|---|---|---|---|
| **A** | Mesmo binário WASM, método novo, modelo em bytes | A versão inicial carregava o modelo com `nlohmann` e `ifstream`: o WASM não tem nenhum dos dois, e JSON e arquivos não são aceitos ali. Com formato binário, passa. Aumenta o `.wasm` de todos | **Mantida após revisão** |
| **B** | Segundo módulo WASM, alimentado pelos documentos JavaScript | Protege quem não usa a peneira, mas precisa converter nomes em texto de volta para enums e repete a libc++ | Reserva, se A passar do limite de tamanho |
| **C** | Reescrever o CRF em TypeScript | Duplica o hashing de 64 bits e todas as features; um desvio degrada o resultado sem gerar erro | Descartada |
| **D** | Acrescentar `probability` aos `hits` do esquema 6 | O esquema rejeita campos novos, e a política de versões exige major e outro esquema | Descartada |
| **E** | Remover as leituras improváveis | Com um corte que reduza de verdade (0,1), apaga leitura correta em 7% a 21% das frases; contraria "preferência pontua, não elimina" | Descartada |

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

Leituras abaixo de 0,01 da melhor ficam atrás de "mostrar *n* leituras improváveis"; as demais
aparecem por ordem de probabilidade. Uma chave liga e desliga a peneira, e o modelo só é
baixado quando ela é ligada. A tela usa "mais provável", nunca "correta": em latim
clássico, a primeira leitura erra em 6% a 13% das palavras.

### 6. Modelo separado do pacote MIT

O modelo deriva de treebanks CC BY-NC-SA, e o pacote `wordswasm` é MIT. A proposta é um
pacote próprio, com licença CC BY-NC-SA, atribuição a PROIEL, ITTB e UDante, versões dos treebanks e SHA-256
do binário. O repositório continua sem modelos nem treebanks.

## Quando sair daqui

Não há pressa em mover `sieve/` para a raiz: ela já é isolada e pode ser ligada ao WASM
de onde está. Mover só faz sentido quando a peneira virar parte mantida do produto.

Já maduro: inferência, formato do modelo, isolamento de JSON e arquivos, igualdade entre
nativo e WASM, tamanho e tempo.

Falta, ainda dentro de `parsers_investigation`:

1. **Uso real.** *Medido em palavras soltas e trechos* e melhorado no treino
   ([CRF.md](CRF.md)). Falta conferir com consultas de pessoas, não só com treebanks.
2. **Estabilizar as features.** Elas mudaram na última versão, e cada mudança invalida os
   modelos já distribuídos.
3. **Fechar a ligação com os `hits`** do esquema 6. *Feito no protótipo*
   ([browser/](browser/README.md)): em 3.114 trechos de teste, cerca de 40 mil palavras,
   toda leitura aponta para um `hit`, e todo `hit` é alcançável.
4. **Ter testes na CI**, com um modelo mínimo gerado no próprio teste. O workflow atual não
   menciona a peneira.

## Fases

Cada fase termina em um critério verificável; se falhar, para ali.

| Fase | Entrega | Critério de aceite |
|---|---|---|
| **1. Separar** | *Pronta em `parsers_investigation/sieve/`.* | Mover para a raiz só depois das condições acima, com os mesmos resultados |
| **2. Formato e lattice** | *Pronta.* | Cumprido: pesos e avaliação idênticos aos de antes da separação |
| **3. WASM** | `loadSieve` e `analyzeLineRanked` no Embind | Aumento do `.wasm` de até 60 kB com gzip; diferença nativo–WASM abaixo de 1e-6; `analyzeLine` sem mudança |
| **4. Pacote e web** | Tipos TypeScript, chave na página, textos em três idiomas | Testes npm e de tipos; sem o modelo, nenhum download a mais; modelo com SHA-256 errado é recusado; todas as leituras alcançáveis |
| **5. Publicar** | Pacote do modelo e notas de versão | Licença do UDante declarada na Release; treino reproduzível a partir dos commits fixados |

**Limite de 60 kB:** é uma escolha minha, cerca de um terço do `.wasm` atual; o protótipo
usou 38 kB, ou 57 kB com a rede. A página ligada aos `hits` usa 61 kB, por carregar também
a classe original. Se o binding definitivo passar, ou o limite sobe ou a hipótese B volta à
mesa.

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
| O build nativo não acusa erros de 32 bits: o protótipo revelou duas conversões e um conflito de nomes que não compilavam | Compilar `sieve/` com Emscripten na CI desde o início da fase 3 |
| O modelo não pode ser usado comercialmente | Pacote opcional e separado; o formato também aceita o modelo aberto (LLCT e CIRCSE), menos preciso |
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

## Decisão sobre o modelo

O projeto é aberto e sem fim comercial, então o modelo escolhido é o não comercial. Em três
ordens de treino, ele superou o aberto em 3,6 a 8,5 pontos em Perseus-train, PROIEL-dev,
ITTB-dev e UDante-dev, e perdeu de 1,0 a 2,0 em CIRCSE-dev.

O CIRCSE (CC BY-SA 4.0) ficou fora porque essa licença não permite acrescentar a restrição
não comercial das outras fontes. O UDante tem licenças contraditórias no próprio
repositório: o modelo segue a do README, CC BY-NC-SA 3.0, e a Release declara isso. Se os
autores pedirem, treinar só com PROIEL e ITTB custa 0,6 ponto em UDante-test e até 0,3 nos
demais.

## Experimento público

Antes das condições de [Quando sair daqui](#quando-sair-daqui), o protótipo pode ser
publicado como experimento opcional em `/WordsWASM/sieve/`, sem fazer parte do produto nem
do npm. Ele também ajuda a reunir consultas de pessoas, que ainda faltam. A publicação está
descrita em [browser/README.md](browser/README.md#publicação).
