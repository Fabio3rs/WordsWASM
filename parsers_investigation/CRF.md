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
| CRF | 93,2% | 86,6% | 94,7% |
| Parser + CRF | 93,2% | 86,9% | 94,4% |

| Frase inteira certa | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Parser manual | 23,5% | 15,6% | 10,3% |
| Parser + CRF | 61,8% | 39,5% | 60,0% |

Peneira com `--keep 0.01` (descarta leituras cem vezes menos prováveis que a
melhor da palavra):

| | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Candidatos por palavra | 2,95 → 1,48 | 3,09 → 1,66 | 3,25 → 1,41 |
| Leitura correta mantida | 99,7% | 98,2% | 99,7% |
| Frases sem nenhuma perda | 97,2% | 87,5% | 97,0% |

## Como ler esses números

- O denominador são as palavras cuja leitura correta existe no lattice: 97,4%,
  96,9% e 98,2% dos tokens. As demais nenhum ranker poderia acertar.
- O alinhamento entre UD e WORDS é automático. Quando os esquemas não distinguem
  duas leituras, ambas contam como certas.
- PROIEL e ITTB testam texto parecido com o treino. Perseus é a estimativa mais
  honesta para texto novo; Propércio, o pior caso, fica em 79,6%.
- O modelo só ordena (S018). Quem elimina continua sendo a gramática, e o conjunto
  de análises aceitas é o mesmo com ou sem ele. A peneira é uma saída à parte.
- Com o CRF sozinho, as árvores melhoram pouco: os scores de arco continuam
  manuais. O modelo de arcos abaixo trata disso.

## Modelo de arcos

As regras manuais ofereciam só 71% a 74% dos arcos anotados nos treebanks: um
advérbio só podia ligar-se ao predicado, uma conjunção só à palavra seguinte.
Nenhum score passaria desse teto. Com `--arc-model`, toda palavra pode ser núcleo
de qualquer outra, e um modelo log-linear estima `P(núcleo | dependente)` a partir
de classe, caso, concordância, lemas, distância, palavras intermediárias,
preposição e conjunção da oração. Um segundo classificador nomeia a relação. A
única regra dura é o par do composto verbal, que é uma forma só.

A árvore continua sendo escolhida pelos decodificadores MST e Eisner, agora numa
passada com raiz única. Em 662 frases de até cinco palavras (30.660 atribuições),
ambos coincidiram com a enumeração exaustiva.

```sh
# --arcs treina o segundo modelo sobre as leituras do CRF: cerca de 1 min.
$CRF train --model build/latin-crf.json --arcs build/latin-arcs.json \
  --conllu la_proiel-ud-train.conllu --conllu la_ittb-ud-train.conllu \
  --exclude la_proiel-ud-test.conllu --exclude la_perseus-ud-test.conllu

$CRF evaluate --model build/latin-crf.json --arcs build/latin-arcs.json \
  --pipeline --conllu la_proiel-ud-test.conllu

build/parsers/parsers_investigation/parsers_investigation \
  --crf-model build/latin-crf.json --arc-model build/latin-arcs.json \
  --text 'Puella in silva rosam videt'
```

Conjuntos de teste completos, mesmo treino da tabela anterior:

| Núcleo certo (UAS) | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Parser manual | 42,1% | 41,8% | 40,4% |
| Parser + CRF | 47,5% | 47,8% | 47,0% |
| Parser + CRF + arcos | 78,7% | 73,6% | 85,5% |

| Núcleo e relação certos (LAS) | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Parser + CRF + arcos | 71,5% | 63,1% | 78,7% |

A morfologia não muda de forma relevante com o modelo de arcos (até 0,2 ponto).

### Pontuação

Só 3% a 4,5% dos arcos curtos dos treebanks atravessam pontuação. O modelo de
arcos usa essa informação: vírgula, travessão e parêntese contam como fronteira
fraca; ponto, dois-pontos, ponto e vírgula, interrogação e exclamação, como forte.
O ponto de um prenome abreviado (`Cn. Pompeius`) não conta. Só arcos que
atravessam uma fronteira recebem essas features, e só quando há pontuação dentro
da frase; em texto sem pontuação elas não existem.

| UAS | Perseus-test | ITTB-test |
|---|---:|---:|
| Modelo anterior, sem pontuação | 72,0% | 83,8% |
| Modelo atual, texto pontuado | **74,5%** | **85,5%** |
| Modelo atual, texto despontuado | 72,5% | 82,8% |

As escolhas foram feitas em PROIEL-dev, ITTB-dev e Perseus-train; Perseus-test
ficou reservado para esta medida. PROIEL não tem pontuação e não mudou (78,5% para
78,7%). `evaluate --strip-punctuation` mede o caso despontuado.

O que não funcionou e ficou de fora:

- **Pontuação no CRF.** Não melhorou a morfologia e piorou Perseus (em amostra de
  700 frases, 85,5% com pontuação e 86,4% com o texto despontuado). No treino, só o
  ITTB é pontuado, e o CRF aprendia os hábitos desse corpus.
- **Repetir no treino cada frase sem a pontuação.** Piorou PROIEL-dev em cerca de
  1 ponto, por dar mais peso ao latim do ITTB.

### Limites

- Os números não são comparáveis aos de parsers UD publicados: a medida
  ignora a pontuação e só usa frases de 2 a 40 palavras, e com a cópula finita como
  núcleo, que é a convenção deste parser.
- Em poesia o acerto cai: 66,3% em Propércio e 62,5% em Ovídio (Perseus).
- As relações seguem os treebanks, sem subtipo. Eles quase não usam `obl:cmp` nem
  `iobj`; por isso cinco fixtures com essas relações deixam de reconhecer a árvore
  gold quando o modelo está ativo.
- Uma fronteira forte ainda não impede erros: em *Si puella venit, nauta rosam
  videt; regina autem dormit*, *regina* é ligada a *videt*.
- O modelo ocupa 33 MB em disco e cerca de 200 MB de memória, e acrescenta meio
  segundo de carga.
- `dependency-projection` e a busca de anexação continuam com as regras manuais.
