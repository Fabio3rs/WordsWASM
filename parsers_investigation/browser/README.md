# Protótipo da peneira no navegador

Uma página que mostra as leituras do WORDS ordenadas pelo contexto da frase, com a
probabilidade de cada uma. As improváveis ficam recolhidas, nunca removidas. Serve para
experimentar; a página, os bindings e os pacotes do produto não mudam.

O plano completo está em [WASM_SIEVE_PLAN.md](../WASM_SIEVE_PLAN.md).

## Montar e abrir

Precisa do Emscripten, de um WWDB completo e dos dois modelos descritos em
[CRF.md](../CRF.md). Os modelos derivam de treebanks não comerciais e não ficam no
repositório.

```sh
emcmake cmake -S parsers_investigation/browser -B build/sieve-browser -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DSIEVE_DATABASE=$PWD/build/sieve-models/words.wwdb \
  -DSIEVE_MODEL=$PWD/build/sieve-models/latin.wwcr \
  -DSIEVE_NETWORK=$PWD/build/sieve-models/latin.wwnr
ninja -C build/sieve-browser
python3 -m http.server 8765 --bind 127.0.0.1 --directory build/sieve-browser/site
```

Depois, abrir <http://localhost:8765/>. Precisa ser `localhost` ou HTTPS: fora disso o
navegador não oferece o SHA-256 com que a página confere os arquivos.

## Conferir

```sh
node parsers_investigation/browser/check.mjs build/sieve-browser/site [TEXTO]
```

`TEXTO` tem uma frase por linha. Para cada uma, o teste exige que os documentos sejam
iguais aos de `analyzeLine`, que toda leitura aponte para um `hit` equivalente, que todo
`hit` seja alcançável e que as probabilidades somem 1.

## Peças

| Arquivo | Papel |
|---|---|
| `bindings.cpp` | Inclui `wasmsrc/main.cpp` e acrescenta `RankedAnalysisEngine` |
| `sieve-engine.mjs` | Usa `words-engine.mjs` pelo `moduleFactory`; soma `loadSieve`, `loadNetwork` e `analyzeLineRanked` |
| `index.html`, `app.mjs`, `sieve.css` | A página, sobre o `styles.css` do produto |
| `check.mjs` | O teste acima |

`analyzeLineRanked(texto, {twoWords, useNetwork})` devolve os documentos do esquema 6, sem
mudança, e uma lista de palavras com índices para os `hits`:

```js
{
  documents,
  words: [{document: 0, token: null, readings: [
    {probability: 0.58, compound: false, hits: [2]},
  ]}],
}
```

Uma leitura composta aponta para os `hits` do documento; as demais, para os da própria
palavra (`documents[document].tokens[token]`, ou o documento quando `token` é nulo).

## Limites

- A página só tem português, e não mostra todos os detalhes da página do produto.
- Texto novo é analisado na thread da página. Um livro inteiro a travaria por um tempo.
