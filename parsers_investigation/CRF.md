# CRF sobre o lattice

Um campo aleatório condicional de cadeia linear escolhe entre as análises que o
WORDS já produziu. Ele não gera texto nem inventa análises: soma pesos de fatos
discretos (caso, concordância com vizinhos, regência da preposição, palavras
funcionais, par de etiquetas adjacentes) e calcula a probabilidade exata de cada
candidato por *forward-backward*. Não há rede neural.

O modelo é opcional. Sem `--crf-model`, o parser se comporta como antes.

## Uso

Os treebanks UD e os modelos derivados têm licença não comercial e ficam fora do
repositório ([PROVENANCE.md](PROVENANCE.md)). Guarde o modelo em `build/`, que o
Git ignora.

```sh
CRF=build/parsers/parsers_investigation/parsers_crf

# Treino: cerca de 15 s para 35 mil frases. --exclude evita vazamento.
$CRF train --model build/latin-crf.json \
  --conllu la_proiel-ud-train.conllu --conllu la_ittb-ud-train.conllu \
  --exclude la_proiel-ud-test.conllu --exclude la_perseus-ud-test.conllu

# Avaliação; --pipeline também mede o parser com e sem o modelo.
$CRF evaluate --model build/latin-crf.json --pipeline \
  --conllu la_proiel-ud-test.conllu

# Peneira: leituras plausíveis (+) e descartáveis (-) de cada palavra.
$CRF sieve --model build/latin-crf.json --text 'Puella in silva rosam videt'

# Parser completo ordenado pelo modelo.
build/parsers/parsers_investigation/parsers_investigation \
  --crf-model build/latin-crf.json --text 'Puella in silva rosam videt'
```

`--grammar-only` treina sem lemas nem formas de palavras, exceto uma lista curta
de palavras funcionais.

## Resultados

Treino em PROIEL-train e ITTB-train, sem nenhuma frase idêntica às dos conjuntos
de desenvolvimento e teste (35.108 frases, 334 mil pesos, 3,6 MB). O peso do CRF
no parser foi escolhido só nos conjuntos de desenvolvimento. Perseus nunca entrou
no treino.

| Tokens certos | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Só frequência | 66,3% | 59,9% | 66,2% |
| Parser manual | 72,7% | 66,9% | 69,9% |
| CRF sem léxico | 91,1% | 85,6% | 93,6% |
| CRF | 93,1% | 86,6% | 94,8% |
| Parser + CRF | 92,9% | 86,9% | 94,2% |

| Frase inteira certa | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Parser manual | 23,5% | 15,6% | 10,3% |
| Parser + CRF | 60,3% | 39,5% | 58,5% |

Peneira com `--keep 0.01` (descarta leituras cem vezes menos prováveis que a
melhor da palavra):

| | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Candidatos por palavra | 2,95 → 1,48 | 3,09 → 1,66 | 3,25 → 1,41 |
| Leitura correta mantida | 99,7% | 98,2% | 99,7% |
| Frases sem nenhuma perda | 97,1% | 87,3% | 97,0% |

## Como ler esses números

- O denominador são as palavras cuja leitura correta existe no lattice: 97,4%,
  96,9% e 98,2% dos tokens. As demais nenhum ranker poderia acertar.
- O alinhamento entre UD e WORDS é automático. Quando os esquemas não distinguem
  duas leituras, ambas contam como certas.
- PROIEL e ITTB testam texto parecido com o treino. Perseus é a estimativa mais
  honesta para texto novo; Propércio, o pior caso, fica em 79,6%.
- O modelo só ordena (S018). Quem elimina continua sendo a gramática, e o conjunto
  de análises aceitas é o mesmo com ou sem ele. A peneira é uma saída à parte.
- As árvores melhoram pouco: ver o UAS abaixo. Os scores de arco
  continuam manuais.

UAS aproximado em 400 frases por corpus, com cópula invertida para o esquema do
parser. A medida serve para comparar as duas linhas, não com outros parsers.

| UAS | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Parser manual | 43,8% | 41,7% | 41,2% |
| Parser + CRF | 50,3% | 48,2% | 46,1% |
