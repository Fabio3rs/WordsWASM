# Protótipo da peneira no navegador

Uma página que mostra as leituras do WORDS ordenadas pelo contexto da frase, com a
probabilidade de cada uma. Um clique na palavra abre todas as leituras. As improváveis ficam recolhidas, nunca removidas. Serve para
experimentar; a página, os bindings e os pacotes do produto não mudam.

O plano completo está em [WASM_SIEVE_PLAN.md](../WASM_SIEVE_PLAN.md).

## Montar e abrir

Precisa do Emscripten, de um WWDB completo e dos dois modelos descritos em
[CRF.md](../CRF.md). Os modelos derivam de treebanks não comerciais e não ficam no
repositório: sem `SIEVE_MODEL` e `SIEVE_NETWORK`, o CMake os baixa da Release do modelo e
confere o SHA-256.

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

## Publicação

A CI monta a página em `/WordsWASM/sieve/` a cada build do `master`, com
[`add-to-site.sh`](add-to-site.sh). Ela usa o banco da página principal, e o link só
aparece lá depois que `check.mjs` passa. Se algo falhar, inclusive o download do modelo, a
página principal é publicada sem o experimento, com um aviso na execução.

Os modelos ficam em uma Release própria. A tag dela **não pode começar com `v`**: as tags
`v*` são versões do código e publicam no npm. Para trocar o modelo:

1. criar uma Release nova, `sieve-model-v0.2` por exemplo, marcada como pré-lançamento, com
   `latin.wwcr` e `latin.wwnr`;
2. atualizar o endereço e os dois SHA-256 em `CMakeLists.txt`, e o link dos créditos em
   `index.html`.

## Conferir

```sh
node parsers_investigation/browser/check.mjs build/sieve-browser/site [TEXTO]
```

`TEXTO` tem uma frase por linha. Para cada uma, o teste exige que os documentos sejam
iguais aos de `analyzeLine`, que toda leitura aponte para um `hit` equivalente, que todo
`hit` seja alcançável, que as probabilidades somem 1 e que analisar em blocos dê o mesmo
resultado.

## Peças

| Arquivo | Papel |
|---|---|
| `bindings.cpp` | Inclui `wasmsrc/main.cpp` e acrescenta `RankedAnalysisEngine` |
| `sieve-engine.mjs` | Usa `words-engine.mjs` pelo `moduleFactory`; soma `loadSieve`, `loadNetwork` e `analyzeLineRanked` |
| `index.html`, `app.mjs`, `sieve.css` | A página, sobre o `styles.css` do produto |
| `blocks.mjs` | Corta um texto longo em blocos de frases |
| `check.mjs` | O teste acima |
| `add-to-site.sh` | Monta, testa e liga o experimento à página principal, na CI |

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

- A página só tem português e não mostra todos os detalhes da página do produto.
- A análise roda na thread da página, em blocos, com progresso e botão de parar. No Chrome,
  20 mil palavras levam 3,8 s, sem parada maior que 0,3 s; 38 mil levam 7,2 s.
- Os cortes ficam entre frases e não mudam nada. Texto sem pontuação é cortado a cada 6.000
  caracteres, o que mudou a primeira leitura de 12 palavras em 20 mil.
