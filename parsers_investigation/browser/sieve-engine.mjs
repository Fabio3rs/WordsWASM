import {createWordsAnalysisEngine} from "./words-engine.mjs";

function consumeVector(values, map = (value) => value) {
  try {
    return Array.from({length: values.size()}, (_, index) => map(values.get(index)));
  } finally {
    values.delete();
  }
}

function copyWord(word) {
  return {
    document: word.document,
    token: word.token < 0 ? null : word.token,
    readings: consumeVector(word.readings, (reading) => ({
      probability: reading.probability,
      compound: reading.compound,
      hits: consumeVector(reading.hits),
    })),
  };
}

/**
 * The usual analysis engine, with models that order the readings by context.
 * Documents keep their schema; the order is a separate list of indices.
 */
export async function createSieveEngine(options = {}) {
  let native;
  let words = null; // filled while a ranked analysis is copied
  let network = false;
  const moduleUrl = new URL("./words_wasm.mjs", import.meta.url);
  const engine = await createWordsAnalysisEngine({
    ...options,
    // The wrapper owns loading and copying; it only gets another native class.
    moduleFactory: async (moduleOptions) => {
      const {default: createModule} = await import(moduleUrl.href);
      const module = await createModule(moduleOptions);
      return {
        AnalysisEngine: function RankedEngine() {
          native = new module.RankedAnalysisEngine();
          return native;
        },
      };
    },
  });
  const plain = native.analyzeLine.bind(native);
  native.analyzeLine = (text, twoWords) => {
    if (words === null) return plain(text, twoWords);
    const ranked = native.analyzeLineRanked(text, twoWords, network);
    words = consumeVector(ranked.words, copyWord);
    return ranked.documents;
  };
  // Checked here because a C++ exception reaches JavaScript without its text.
  const loaded = new Set();
  const load = (operation, bytes) => {
    const problem = native[operation](bytes);
    if (problem !== "") throw new Error(problem);
    loaded.add(operation);
  };

  return Object.freeze({
    ...engine,
    loadSieve: (bytes) => load("loadSieve", bytes),
    loadNetwork: (bytes) => load("loadNetwork", bytes),
    analyzeLineRanked(text, {twoWords, useNetwork = false} = {}) {
      if (!loaded.has("loadSieve") || (useNetwork && !loaded.has("loadNetwork"))) {
        throw new Error("the model of the sieve is not loaded");
      }
      words = [];
      network = useNetwork;
      try {
        const documents = engine.analyzeLine(text, {twoWords});
        return {schema: "whitakers-words.sieve", schemaVersion: 1, documents, words};
      } finally {
        words = null;
      }
    },
  });
}

/** The hits of one reading of `word`, wherever they are in the documents. */
export function readingHits(analysis, word, reading) {
  const document = analysis.documents[word.document];
  const {hits} = reading.compound || word.token === null
    ? document : document.tokens[word.token];
  return reading.hits.map((index) => hits[index]);
}
