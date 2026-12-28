import {createSieveEngine, readingHits} from "./sieve-engine.mjs";

const find = (selector) => document.querySelector(selector);
const ui = {
  loader: find("#loader"),
  loaderText: find("#loader-text"),
  form: find("#query-form"),
  controls: find("#query-controls"),
  input: find("#latin-input"),
  sieve: find("#use-sieve"),
  network: find("#use-network"),
  results: find("#results"),
};

// Readings this many times less likely than the best one start folded.
const unlikelyRatio = 0.01;
// Below this, the first reading is marked as doubtful.
const doubtful = 0.7;

const labels = {
  part: {
    noun: "substantivo", pronoun: "pronome", adjective: "adjetivo",
    numeral: "numeral", adverb: "advérbio", verb: "verbo",
    participle: "particípio", supine: "supino", preposition: "preposição",
    conjunction: "conjunção", interjection: "interjeição",
  },
  case: {
    nominative: "nominativo", vocative: "vocativo", genitive: "genitivo",
    locative: "locativo", dative: "dativo", ablative: "ablativo",
    accusative: "acusativo",
  },
  number: {singular: "singular", plural: "plural"},
  gender: {
    masculine: "masculino", feminine: "feminino", neuter: "neutro",
    common: "comum",
  },
  tense: {
    present: "presente", imperfect: "imperfeito", future: "futuro",
    perfect: "perfeito", pluperfect: "mais-que-perfeito",
    "future-perfect": "futuro perfeito",
  },
  mood: {
    indicative: "indicativo", subjunctive: "subjuntivo",
    imperative: "imperativo", infinitive: "infinitivo", participle: "particípio",
  },
  voice: {active: "ativa", passive: "passiva"},
  degree: {
    positive: "positivo", comparative: "comparativo", superlative: "superlativo",
  },
};
const label = (group, value) => labels[group][value] ?? value;

let engine;
let assets;
const loaded = new Set();

function element(tag, className, text) {
  const output = document.createElement(tag);
  if (className) output.className = className;
  if (text !== undefined) output.textContent = text;
  return output;
}

function showStatus(text, state = "") {
  ui.loader.className = `loader ${state}`;
  ui.loaderText.textContent = text;
}

const kilobytes = (bytes) =>
  `${Math.round(bytes / 1000).toLocaleString("pt-BR")} kB`;

async function download({file, bytes, sha256}) {
  showStatus(`Baixando ${file} (${kilobytes(bytes)})…`);
  const response = await fetch(new URL(file, import.meta.url));
  if (!response.ok) throw new Error(`${file}: HTTP ${response.status}`);
  const data = await response.arrayBuffer();
  if (!globalThis.crypto?.subtle) {
    throw new Error("abra a página por localhost ou HTTPS para conferir os arquivos");
  }
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", data));
  const actual = Array.from(digest, (byte) => byte.toString(16).padStart(2, "0"));
  if (actual.join("") !== sha256) throw new Error(`${file} não é o arquivo esperado`);
  return new Uint8Array(data);
}

// Models are only downloaded when they are first needed.
async function requireModel(name, operation) {
  if (loaded.has(name)) return;
  engine[operation](await download(assets[name]));
  loaded.add(name);
}

function traits(hit) {
  const {morphology} = hit;
  return [
    label("part", hit.partOfSpeech),
    morphology.case && label("case", morphology.case),
    morphology.person && `${morphology.person}ª pessoa`,
    morphology.number && label("number", morphology.number),
    morphology.gender && label("gender", morphology.gender),
    morphology.tense && label("tense", morphology.tense),
    morphology.mood && label("mood", morphology.mood),
    morphology.voice && `voz ${label("voice", morphology.voice)}`,
    morphology.degree && morphology.degree !== "positive" &&
      label("degree", morphology.degree),
    morphology.governs && `rege ${label("case", morphology.governs)}`,
  ].filter(Boolean);
}

const title = (hit) => hit.kind === "artificial"
  ? `Numeral romano: ${hit.artificial.value}` : hit.lemma;

function percent(probability) {
  if (probability < 0.001) return "< 0,1%";
  if (probability > 0.99) return "> 99%"; // never shown as certain
  return probability.toLocaleString("pt-BR",
    {style: "percent", maximumFractionDigits: probability < 0.1 ? 1 : 0});
}

function renderReading({probability, compound, hits}) {
  const [first] = hits;
  const row = element("section", "ranked");
  if (probability === null) {
    row.classList.add("is-plain");
  } else {
    const score = element("div", "probability", percent(probability));
    const bar = element("div", "probability__bar");
    bar.style.setProperty("--share", probability);
    score.append(bar);
    row.append(score);
  }
  const body = element("div");
  body.append(element("h3", "", [...new Set(hits.map(title))].join(", ")));
  const list = element("ul", "traits");
  for (const trait of traits(first)) list.append(element("li", "", trait));
  if (compound) {
    list.append(element("li", "", `tempo composto: ${first.form.recognized}`));
  }
  body.append(list);
  // Different dictionary entries can share a reading; show each once.
  const entries = new Map(hits.map((hit) => [hit.lexemeId, hit]));
  for (const {dictionaryForm, meaning} of entries.values()) {
    if (!meaning) continue;
    const line = element("p", "meaning");
    line.append(element("b", "", dictionaryForm), ": ");
    const english = element("span", "", meaning);
    english.lang = "en";
    line.append(english);
    body.append(line);
  }
  row.append(body);
  return row;
}

// One entry per word of the text, with or without probabilities.
function wordsOf(analysis) {
  const query = (word) => {
    const document = analysis.documents[word.document];
    return (word.token === null ? document : document.tokens[word.token]).query.text;
  };
  return analysis.words.map((word) => ({
    text: query(word),
    document: analysis.documents[word.document],
    readings: word.readings.map((reading) => ({
      ...reading, hits: readingHits(analysis, word, reading),
    })),
  }));
}

function plainWords(documents) {
  return documents.map((document) => ({
    text: document.query.text,
    document,
    readings: document.hits.map((hit) => ({
      probability: null, compound: hit.kind === "compound", hits: [hit],
    })),
  }));
}

function renderGloss(words) {
  const list = element("ul", "gloss");
  for (const [index, {text, readings}] of words.entries()) {
    const link = element("a");
    link.href = `#word-${index}`;
    link.append(element("strong", "", text));
    if (readings.length === 0) {
      link.append("sem leitura");
    } else {
      const [best] = readings;
      const [hit] = best.hits;
      const all = traits(hit);
      link.append(
        best.compound ? `${title(hit)} (${hit.form.recognized})` : title(hit),
        element("br"),
        (hit.partOfSpeech === "verb" ? all.slice(1, 4) : all.slice(0, 3)).join(" · "),
        element("br"), percent(best.probability));
      if (best.probability < doubtful) link.className = "is-doubtful";
    }
    const item = element("li");
    item.append(link);
    list.append(item);
  }
  return [list, element("p", "gloss-note",
    "Leitura mais provável de cada palavra. Borda tracejada: abaixo de " +
    `${percent(doubtful)}, vale conferir as outras.`)];
}

function renderWord({text, document, readings}, index) {
  const card = element("article", "query-card");
  card.id = `word-${index}`;
  const header = element("header", "query-card__header");
  header.append(element("h2", "", text),
    element("span", "part-of-speech", readings.length === 1
      ? "1 leitura" : `${readings.length} leituras`));
  card.append(header);
  if (readings.length === 0) {
    const split = document.suggestions[0]?.segments
      .map((segment) => segment.text).join(" + ");
    card.append(element("p", "diagnostics", split
      ? `Não está no dicionário. Possível divisão: ${split}.`
      : "Não está no dicionário."));
    return card;
  }
  const limit = readings[0].probability * unlikelyRatio;
  const likely = readings.filter(({probability}) => probability >= limit);
  const unlikely = readings.filter(({probability}) => probability < limit);
  for (const reading of likely) card.append(renderReading(reading));
  if (unlikely.length > 0) {
    const details = element("details", "unlikely");
    details.append(element("summary", "", unlikely.length === 1
      ? "Mostrar 1 leitura improvável"
      : `Mostrar ${unlikely.length} leituras improváveis`));
    for (const reading of unlikely) details.append(renderReading(reading));
    card.append(details);
  }
  return card;
}

async function analyze() {
  const text = ui.input.value.trim();
  if (!engine || text === "") return;
  ui.controls.disabled = true;
  try {
    const ranked = ui.sieve.checked;
    const useNetwork = ranked && ui.network.checked;
    if (ranked) await requireModel("model", "loadSieve");
    if (useNetwork) await requireModel("network", "loadNetwork");
    showStatus("Pronto", "is-ready");

    const start = performance.now();
    const words = ranked
      ? wordsOf(engine.analyzeLineRanked(text, {twoWords: true, useNetwork}))
      : plainWords(engine.analyzeLine(text, {twoWords: true}));
    const elapsed = (performance.now() - start)
      .toLocaleString("pt-BR", {maximumFractionDigits: 1});
    ui.results.replaceChildren(
      element("p", "result-summary", `Analisado em ${elapsed} ms`),
      ...(ranked && words.length > 1 ? renderGloss(words) : []),
      ...(words.length > 0 ? words.map(renderWord)
        : [element("p", "empty-state", "Não há nenhuma palavra no texto.")]),
    );
  } catch (error) {
    showStatus(`Não foi possível analisar: ${error.message}`, "is-error");
  } finally {
    ui.controls.disabled = false;
    ui.network.disabled = !ui.sieve.checked;
  }
}

ui.form.addEventListener("submit", (event) => {
  event.preventDefault();
  void analyze();
});
ui.input.addEventListener("keydown", (event) => {
  if (event.key === "Enter" && (event.ctrlKey || event.metaKey)) {
    event.preventDefault();
    ui.form.requestSubmit();
  }
});
for (const option of [ui.sieve, ui.network]) {
  option.addEventListener("change", () => void analyze());
}
for (const example of document.querySelectorAll(".examples button")) {
  example.addEventListener("click", () => {
    ui.input.value = example.textContent;
    ui.form.requestSubmit();
  });
}

try {
  const response = await fetch(new URL("./assets.json", import.meta.url));
  if (!response.ok) throw new Error(`assets.json: HTTP ${response.status}`);
  assets = await response.json();
  engine = await createSieveEngine({databaseBytes: await download(assets.database)});
  await analyze();
} catch (error) {
  showStatus(`Não foi possível iniciar: ${error.message}`, "is-error");
}
