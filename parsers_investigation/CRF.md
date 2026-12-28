# CRF sobre o lattice

Um campo aleatório condicional de cadeia linear escolhe entre as análises que o
WORDS já produziu. Ele não gera texto nem inventa análises: soma pesos de fatos
discretos (caso, concordância com vizinhos, regência da preposição, palavras
funcionais, par de etiquetas adjacentes) e calcula a probabilidade exata de cada
candidato por *forward-backward*. Não há rede neural.

O modelo é opcional. Sem `--crf-model`, o parser se comporta como antes.

## Uso

A maioria dos treebanks UD tem licença não comercial; eles e os modelos derivados
ficam fora do repositório ([PROVENANCE.md](PROVENANCE.md)). Guarde o modelo em
`build/`, que o Git ignora.

```sh
CRF=build/parsers/parsers_investigation/parsers_crf

# Treino: menos de um minuto. --exclude evita vazamento.
$CRF train --model build/latin.wwcr \
  --conllu la_proiel-ud-train.conllu --conllu la_ittb-ud-train.conllu \
  --exclude la_proiel-ud-test.conllu --exclude la_perseus-ud-test.conllu

# Ajusta o grau de certeza em texto fora do treino; altera o próprio modelo.
$CRF calibrate --model build/latin.wwcr --conllu la_perseus-ud-train.conllu

# Avaliação; --pipeline também mede o parser com e sem o modelo.
$CRF evaluate --model build/latin.wwcr --pipeline \
  --conllu la_proiel-ud-test.conllu

# Peneira: leituras plausíveis (+) e improváveis (-) de cada palavra.
$CRF sieve --model build/latin.wwcr --text 'Puella in silva rosam videt'

# Parser completo ordenado pelo modelo.
build/parsers/parsers_investigation/parsers_investigation \
  --crf-model build/latin.wwcr --text 'Puella in silva rosam videt'
```

`--grammar-only` treina sem lemas nem formas de palavras, exceto uma lista curta
de palavras funcionais.

O modelo é um arquivo binário compacto. Modelos antigos em JSON precisam ser
treinados de novo.

## Organização

`sieve/` contém só o necessário para usar um modelo: features, inferência, leitura
do modelo a partir de bytes e ordenação das leituras de uma linha. Depende apenas
de `words_core`. A configuração do CMake falha se algum arquivo dali incluir JSON ou
cabeçalhos de arquivo. Treino, arquivos e treebanks ficam fora, em
`crf_training.cpp`, `treebank.cpp` e `crf_tool.cpp`.

`rank_line` recebe o resultado de `analyze_line`, sem analisar o texto de novo,
corta a linha em frases e devolve as leituras ordenadas. Cada uma aponta para as
análises de origem do WORDS; nenhuma é removida.

## Resultados

Três modelos, treinados sem nenhuma frase idêntica às dos conjuntos de
desenvolvimento e teste:

- **Local:** PROIEL, ITTB, CIRCSE e UDante; 36.747 frases, 385 mil pesos, 771 kB
  (540 kB com gzip).
- **Não comercial:** PROIEL, ITTB e UDante, todos tratados como CC BY-NC-SA; 35.867 frases, 367 mil pesos,
  735 kB (517 kB com gzip). É o escolhido para distribuir.
- **Aberto:** LLCT e CIRCSE, ambos CC BY-SA 4.0; 6.048 frases, 140 mil pesos, 284 kB
  (220 kB com gzip).

Conjuntos de teste, usados só depois de todas as escolhas:

| Tokens certos | PROIEL | Perseus | ITTB | CIRCSE | UDante |
|---|---:|---:|---:|---:|---:|
| Só frequência | 66,3% | 61,8% | 66,2% | 59,1% | 66,4% |
| Parser manual | 72,7% | 68,2% | 69,9% | – | – |
| CRF aberto | 87,3% | 85,4% | 86,6% | 84,6% | 85,3% |
| CRF não comercial | 93,1% | 87,2% | **95,6%** | 83,1% | 90,4% |
| CRF local | **93,3%** | **87,4%** | **95,6%** | **85,3%** | **90,5%** |

Peneira com `--keep 0.01` (separa leituras cem vezes menos prováveis que a melhor da
palavra):

| | PROIEL | Perseus | ITTB |
|---|---:|---:|---:|
| Leituras por palavra, sem corte | 2,95 | 3,01 | 3,25 |
| Local: leituras / correta mantida / frases intactas | 1,79 / 99,9% / 99,7% | 2,01 / 99,6% / 97,2% | 1,69 / 99,9% / 99,7% |
| Não comercial: leituras / correta mantida / frases intactas | 1,82 / 100,0% / 99,6% | 2,07 / 99,6% / 97,0% | 1,71 / 100,0% / 99,6% |
| Aberto: leituras / correta mantida / frases intactas | 2,30 / 99,7% / 97,1% | 2,47 / 99,8% / 98,5% | 2,39 / 99,9% / 99,0% |

### Palavras soltas e trechos curtos

Quem usa a página nem sempre digita uma frase. Aqui os mesmos conjuntos de teste foram
cortados em trechos, sem pontuação, e cada um foi analisado sozinho (`--window N`).
Modelo não comercial; entre parênteses, a versão treinada só com frases inteiras:

| Tokens certos | PROIEL | Perseus | ITTB | CIRCSE | UDante |
|---|---:|---:|---:|---:|---:|
| 1 palavra, só frequência | 66,3% | 61,9% | 66,2% | 59,2% | 66,5% |
| 1 palavra | 85,7% (82,1%) | 80,3% (76,3%) | 86,1% (81,1%) | 76,7% (73,1%) | 83,0% (77,7%) |
| 2 palavras | 89,5% (88,3%) | 83,3% (81,1%) | 91,3% (89,3%) | 79,5% (77,6%) | 86,4% (84,2%) |
| 3 palavras | 90,5% (90,1%) | 84,9% (83,1%) | 92,2% (91,1%) | 80,7% (79,7%) | 87,5% (86,3%) |

Sem contexto, a palavra solta tem um teto: escolher sempre a melhor leitura fixa de cada
forma acertaria de 91% a 94%. O corte de 0,01 mantém a leitura correta em pelo menos 99,5% dos
casos em todos os tamanhos.

### Calibração

Sem ajuste, os modelos afirmam mais certeza do que têm: ao indicar cerca de 85%, o
aberto acertava 70%. `calibrate` divide todos os scores por uma temperatura, escolhida
pela perda logarítmica em Perseus-train, PROIEL-dev e CIRCSE-dev juntos; no modelo não
comercial, sem CIRCSE-dev.

| | Temperatura | Erro nos conjuntos de ajuste | Erro nos testes |
|---|---:|---:|---:|
| Local | 1,45 | 2,6% → 0,9% | 1,1% a 2,5% |
| Não comercial | 1,50 | 2,9% → 0,9% | 1,1% a 2,8% |
| Aberto | 1,70 | 5,0% → 1,7% | 1,3% a 3,1% |

O erro é a distância média entre a certeza afirmada e o acerto, em dez faixas. A
sequência mais provável não muda. O corte de 0,01 fica mais prudente: descarta menos
e quase não perde leituras corretas.

### O que melhorou a versão atual

- **Média dos pesos** ao longo do treino: em quatro sementes, ganhou em média de 0,3 a
  0,6 ponto em Perseus-train, PROIEL-dev e ITTB-dev, no modelo aberto, e reduziu o
  excesso de certeza.
- **Evidência de caso na oração:** tipos de verbo mais próximos, presença de outro
  nominativo ou acusativo certo e caso do outro lado de uma conjunção. Ganhou de 0,1 a
  0,6 ponto na maioria dos conjuntos de desenvolvimento, em duas sementes.

- **Trechos no treino:** cada frase entra também com um trecho sorteado de 1 a 3 palavras.
  Antes, o modelo tomava o começo e o fim de um trecho por começo e fim de frase. As frases
  inteiras não mudaram.
- **Regência:** o lema dos verbos próximos, combinado com o caso. Em seis sementes, ganhou
  de 0,1 a 0,3 ponto em frases inteiras nos cinco conjuntos de desenvolvimento.

Testado e não adotado:

- Lemas vizinhos, terminações da palavra e concordância a até oito palavras: ganhos dentro
  do ruído, e os lemas vizinhos aumentam o modelo em 40%.
- Média de três treinos num só modelo: 0,1 a 0,3 ponto por três vezes o tempo de treino.
- Perseus-train no treino: cerca de 0,3 ponto em CIRCSE. Vale para um modelo final, mas
  retira a melhor medida de texto novo enquanto o modelo ainda muda.

Também não ajudaram: mais épocas, ignorar o léxico em parte das frases e treinar sem
léxico. Mais regularização só reduziu o excesso de certeza.

Metade dos erros restantes é de caso, sobretudo nominativo por acusativo em neutros e
dativo por ablativo. Um terço é de classe: advérbio por conjunção (*quam*, *neque*),
adjetivo por nome, particípio por adjetivo. Parte destes é divergência de convenção
entre o WORDS e os treebanks.

## Rede neural ao lado do CRF

`sieve/neural_ranker.cpp` é uma rede pequena que pontua as mesmas leituras do CRF. Como
ele, só escolhe entre o que o WORDS oferece: não gera texto, não é modelo de linguagem e
não usa pesos pré-treinados. Sozinha, acerta o mesmo que o CRF, mas erra em outros
lugares. Por isso entra como evidência dentro dele, e as duas metades de um composto
continuam juntas.

Cada leitura é descrita por 17 categorias (classe, caso, tempo, frequência...) e pelos
pares e trios de letras do lema; cada palavra, pelas leituras e pela forma. Duas camadas
de atenção olham até 32 palavras para cada lado. São 187 mil pesos de 8 bits.

```sh
# Exemplos de treino: frases inteiras e, com outra semente, trechos de 1 a 3 palavras.
$CRF lattices --out build/whole.lat --conllu la_proiel-ud-train.conllu ... --exclude ...
$CRF lattices --out build/pieces.lat --fragments 1 --conllu ... --exclude ...

# Só este passo usa Python e PyTorch: 16 épocas, cerca de 1 min numa RX 7900 XTX.
python3.11 train_network.py --train build/whole.lat --fragments build/pieces.lat \
  --source la_proiel-ud-train.conllu ... --out build/latin.wwnr

# Quanto vale cada modelo, medido fora do treino; grava no arquivo da rede.
$CRF calibrate --model build/latin.wwcr --network build/latin.wwnr --conllu ...
$CRF evaluate --model build/latin.wwcr --network build/latin.wwnr --conllu ...
```

Conjuntos de teste, com o CRF não comercial e uma rede treinada nas mesmas fontes:

| | PROIEL | Perseus | ITTB | CIRCSE | UDante |
|---|---:|---:|---:|---:|---:|
| Tokens certos, CRF | 93,1% | 87,2% | 95,6% | 83,2% | 90,4% |
| Tokens certos, CRF + rede | **94,4%** | **88,2%** | **96,7%** | **84,6%** | **91,4%** |
| Frase inteira certa, CRF | 61,7% | 44,6% | 64,8% | 34,0% | 34,4% |
| Frase inteira certa, CRF + rede | **66,7%** | **46,7%** | **71,6%** | **36,0%** | 34,4% |
| Trecho de 3 palavras, CRF | 90,5% | 84,9% | 92,2% | 80,7% | 87,5% |
| Trecho de 3 palavras, CRF + rede | 90,9% | 84,7% | 92,6% | 81,3% | 87,6% |

- Outra semente deu o mesmo ganho nos conjuntos de desenvolvimento (diferença de até 0,3).
- Com uma palavra a rede piorava o CRF, e com duas não ajudava, nas duas sementes. Por isso
  só é usada a partir de três.
- As árvores mudam pouco: de −0,5 a +0,2 ponto de UAS. O modelo de arcos foi treinado sobre
  as escolhas do CRF sozinho.
- Custo: 209 kB (202 kB com gzip) e 16 µs por palavra no build nativo.
- O C++ reproduz o PyTorch com diferença de probabilidade de até 1e-6 em 47.675 leituras. O
  teste automático compara os dois numa rede de pesos inventados.
- Redes de 0,5 a 1,3 milhão de pesos renderam no máximo 0,4 ponto a mais.

## Como ler esses números

- O denominador são as palavras cuja leitura correta existe no lattice: 97,4% em
  PROIEL, 96,2% em Perseus, 98,2% em ITTB, 95,8% em CIRCSE e 90,6% em UDante. As
  demais nenhum ranker poderia acertar.
- O alinhamento entre UD e WORDS é automático. Quando os esquemas não distinguem
  duas leituras, ambas contam como certas.
- Perseus nunca entrou no treino e é a estimativa mais honesta para texto novo. O
  arquivo `train` dele serve para escolhas e calibração; os números acima são só do
  arquivo `test`. Ali o pior caso do modelo não
  comercial é Ovídio, com 83,0%.
- Trocar a ordem das frases de treino muda os números em até 0,7 ponto.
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
$CRF train --model build/latin.wwcr --arcs build/latin-arcs.json \
  --conllu la_proiel-ud-train.conllu --conllu la_ittb-ud-train.conllu \
  --exclude la_proiel-ud-test.conllu --exclude la_perseus-ud-test.conllu

$CRF evaluate --model build/latin.wwcr --arcs build/latin-arcs.json \
  --pipeline --conllu la_proiel-ud-test.conllu

build/parsers/parsers_investigation/parsers_investigation \
  --crf-model build/latin.wwcr --arc-model build/latin-arcs.json \
  --text 'Puella in silva rosam videt'
```

Conjuntos de teste, com os mesmos treinos da seção de resultados:

| Núcleo certo (UAS) | PROIEL | Perseus | ITTB | CIRCSE | UDante |
|---|---:|---:|---:|---:|---:|
| Parser manual | 42,1% | 44,3% | 40,4% | – | – |
| Parser + CRF local (versão anterior) | 46,8% | 49,9% | 47,1% | – | – |
| Com arcos, aberto | 67,1% | 70,2% | 69,1% | 64,6% | 58,1% |
| Com arcos, não comercial | **78,6%** | 74,7% | 85,4% | 63,0% | **67,9%** |
| Com arcos, local | 78,2% | **75,3%** | **85,5%** | **65,9%** | **67,9%** |

| Núcleo e relação certos (LAS) | PROIEL | Perseus | ITTB | CIRCSE | UDante |
|---|---:|---:|---:|---:|---:|
| Com arcos, aberto | 55,5% | 58,8% | 55,7% | 56,5% | 44,6% |
| Com arcos, não comercial | **71,4%** | 64,5% | **78,9%** | 53,5% | 56,2% |
| Com arcos, local | 71,1% | **64,9%** | **78,9%** | **57,3%** | **56,4%** |

### Pontuação

Só 3% a 4,5% dos arcos curtos dos treebanks atravessam pontuação. O modelo de
arcos usa essa informação: vírgula, travessão e parêntese contam como fronteira
fraca; ponto, dois-pontos, ponto e vírgula, interrogação e exclamação, como forte.
O ponto de um prenome abreviado (`Cn. Pompeius`) não conta. Só arcos que
atravessam uma fronteira recebem essas features, e só quando há pontuação dentro
da frase; em texto sem pontuação elas não existem.

Medido com a primeira versão do CRF e treino só em PROIEL e ITTB:

| UAS | Perseus-test | ITTB-test |
|---|---:|---:|
| Sem as features, texto pontuado | 72,0% | 83,8% |
| Com as features, texto pontuado | **74,5%** | **85,5%** |
| Com as features, texto despontuado | 72,5% | 82,8% |

As escolhas foram feitas em PROIEL-dev, ITTB-dev e Perseus-train; Perseus-test
ficou reservado para esta medida. PROIEL não tem pontuação e não mudou (78,5% para
78,7%). `evaluate --strip-punctuation` mede o caso despontuado.

O que não funcionou e ficou de fora:

- **Pontuação no CRF.** Não melhorou a morfologia e piorou Perseus (em amostra de
  700 frases, 85,5% com pontuação e 86,4% com o texto despontuado). No treino, só o
  ITTB é pontuado, e o CRF aprendia os hábitos desse corpus.
- **Repetir no treino cada frase sem a pontuação.** Piorou PROIEL-dev em cerca de
  1 ponto, por dar mais peso ao latim do ITTB.

### Escolha dos treebanks

Medida com a primeira versão do CRF:

- **CIRCSE e UDante** no treino local: em Perseus-test, a UAS foi de 74,5% para 75,5%; em
  CIRCSE-test, de 62,9% para 65,9%. PROIEL, ITTB e UDante variaram dentro do ruído.
- **LLCT** no treino local: descartado, porque baixou Perseus-train em cerca de 1 ponto de
  UAS (amostra de 400 frases, um treino). São documentos legais de 774 a 897, com
  grafia fora do padrão; a análise gold está no lattice em só 78% das palavras.

No modelo aberto, já com a média dos pesos e em quatro sementes, juntar o LLCT ao
CIRCSE rendeu 0,5 ponto em PROIEL-dev e 1 ponto em ITTB-dev, empatou em Perseus-train e
perdeu 1,4 em CIRCSE-dev. Só com CIRCSE, o modelo teria 174 kB.

### Limites

- Os números não são comparáveis aos de parsers UD publicados: a medida
  ignora a pontuação e só usa frases de 2 a 40 palavras, e com a cópula finita como
  núcleo, que é a convenção deste parser.
- Em poesia o acerto cai: 63,6% de UAS em Ovídio (Perseus-test, modelo não
  comercial).
- As relações seguem os treebanks, sem subtipo. Eles quase não usam `obl:cmp` nem
  `iobj`; por isso cinco fixtures com essas relações deixam de reconhecer a árvore
  gold quando o modelo está ativo.
- Uma fronteira forte ainda não impede erros: em *Si puella venit, nauta rosam
  videt; regina autem dormit*, *regina* é ligada a *videt*.
- O modelo ocupa 33 MB em disco e cerca de 200 MB de memória, e acrescenta meio
  segundo de carga.
- `dependency-projection` e a busca de anexação continuam com as regras manuais.
