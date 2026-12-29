// node check.mjs SITE [TEXT]: checks a built site against a text with one
// sentence per line. Without a text it uses a few built-in lines.
import {readFileSync} from "node:fs";
import {deepStrictEqual, ok, rejects, throws} from "node:assert/strict";
import {resolve} from "node:path";
import {pathToFileURL} from "node:url";

const [, , site, text] = process.argv;
const file = (name) => resolve(site, name);
const {createSieveEngine, readingHits} =
  await import(pathToFileURL(file("sieve-engine.mjs")).href);
const {splitBlocks} = await import(pathToFileURL(file("blocks.mjs")).href);
const {database} = JSON.parse(readFileSync(file("assets.json"), "utf8"));
const moduleOptions = {wasmBinary: readFileSync(file("words_wasm.wasm"))};
const engine = await createSieveEngine(
  {databaseBytes: new Uint8Array(readFileSync(file(database.file))), moduleOptions});

const model = new Uint8Array(readFileSync(file("latin.wwcr")));
const network = new Uint8Array(readFileSync(file("latin.wwnr")));
throws(() => engine.analyzeLineRanked("rosa"), /not loaded/);
deepStrictEqual(engine.analyzeLine("rosa")[0].status, "analyzed");
throws(() => engine.loadSieve(model.subarray(0, 1000)), /corrupt/);
throws(() => engine.loadSieve(network), /model/);
engine.loadSieve(model);
throws(() => engine.analyzeLineRanked("rosa", {useNetwork: true}), /not loaded/);
throws(() => engine.loadNetwork(network.subarray(0, 1000)), /truncated/);
engine.loadNetwork(network);
await rejects(createSieveEngine({databaseBytes: model, moduleOptions}));

const lines = text ? readFileSync(text, "utf8").split("\n").filter(Boolean) : [
  "", " ", "...", "rosa", "xyzzy", "Puella in silva rosam videt.", "Arma virumque cano",
  "Urbs a militibus capta est. Amata est puella", "anno XIV rex mortuus est",
  "quae amatum iri dicitur", "mālum mălum", "respublica",
];
const counts = {lines: lines.length, words: 0, readings: 0, compounds: 0,
  numerals: 0, unknown: 0, unranked: 0, moved: 0};
const unranked = new Set();
const elapsed = {analysis: 0, crf: 0, both: 0};
const timed = (name, run) => {
  const start = performance.now();
  const result = run();
  elapsed[name] += performance.now() - start;
  return result;
};
for (const line of lines) {
  const options = {twoWords: true};
  const documents = timed("analysis", () => engine.analyzeLine(line, options));
  timed("crf", () => engine.analyzeLineRanked(line, options));
  const analysis = timed("both",
    () => engine.analyzeLineRanked(line, {...options, useNetwork: true}));
  deepStrictEqual(analysis.documents, documents, `documents changed: ${line}`);

  // With a compound, the document repeats the hits of its first word.
  const missing = new Set(analysis.documents.flatMap(({hits, tokens}) => {
    const repeated = new Set(tokens.flatMap((token) => token.hits.map((hit) => JSON.stringify(hit))));
    return [...tokens.flatMap((token) => token.hits),
      ...hits.filter((hit) => !repeated.has(JSON.stringify(hit)))];
  }));
  deepStrictEqual(analysis.words.length, /[\p{L}\p{N}]/u.test(line)
    ? documents.reduce((total, {tokens}) => total + Math.max(1, tokens.length), 0)
    : 0, line);
  for (const word of analysis.words) {
    ++counts.words;
    if (word.readings.length === 0) ++counts.unknown;
    let sum = 0;
    let last = 1 + 1e-9;
    let previous = -1;
    for (const reading of word.readings) {
      const hits = readingHits(analysis, word, reading);
      ok(hits.length > 0 && hits.every(Boolean), `dangling reading: ${line}`);
      ok(reading.probability <= last, `readings out of order: ${line}`);
      last = reading.probability;
      sum += reading.probability;
      ++counts.readings;
      counts.compounds += reading.compound;
      counts.numerals += hits[0].kind === "artificial";
      counts.moved += reading.hits[0] < previous;
      previous = reading.hits[0];
      // Hits of one reading may differ in entry, not in what is shown.
      for (const hit of hits) {
        deepStrictEqual([hit.kind === "compound", hit.partOfSpeech,
          hit.morphology.case, hit.morphology.tense, hit.morphology.mood],
        [reading.compound, hits[0].partOfSpeech, hits[0].morphology.case,
          hits[0].morphology.tense, hits[0].morphology.mood], line);
        missing.delete(hit);
      }
    }
    ok(word.readings.length === 0 || Math.abs(sum - 1) < 1e-6, `sum ${sum}: ${line}`);
  }
  counts.unranked += missing.size;
  for (const hit of missing) unranked.add(`${hit.form.recognized}: ${hit.lemma}`);
}
// The page analyzes a long text in blocks: same words, same probabilities.
const joined = lines.join(" ");
const flat = (part) => {
  const analysis = engine.analyzeLineRanked(part, {twoWords: true, useNetwork: true});
  return analysis.words.map((word) => word.readings.map((reading) =>
    [reading.probability, readingHits(analysis, word, reading)]));
};
const whole = flat(joined);
const sentences = splitBlocks(joined, {limit: Infinity});
deepStrictEqual(sentences.flatMap(flat), whole, "blocks changed the result");
counts.blocks = sentences.length;
// Without punctuation a block may end inside a sentence; count what changes.
const cut = splitBlocks(joined).flatMap(flat);
deepStrictEqual(cut.length, whole.length);
counts.changedByCuts = cut.filter((word, index) =>
  JSON.stringify(word[0]?.[1]) !== JSON.stringify(whole[index][0]?.[1])).length;
if (unranked.size > 0) console.log("hits without a reading:", [...unranked].slice(0, 20));
deepStrictEqual(counts.unranked, 0, "some hits cannot be reached");
console.log("sieve browser check: passed", counts);
console.log(Object.entries(elapsed).map(([name, milliseconds]) =>
  `${name} ${(milliseconds * 1000 / Math.max(1, counts.words)).toFixed(0)} us/word`).join(", "));
engine.dispose();
