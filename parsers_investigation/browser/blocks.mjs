// Where the sieve also ends a sentence, so blocks give the same result as the
// whole text. The five letters rule out abbreviations such as "Cn." and "Sex.".
const sentenceEnd = /(?<=\p{L}{5}[.?!])\s+/u;

/**
 * Cuts a text into runs of whole sentences of at least `size` characters. A
 * text without punctuation is cut at a space every `limit` characters, which
 * can change the reading of the few words around the cut.
 */
export function splitBlocks(text, {size = 1200, limit = 6000} = {}) {
  const blocks = [];
  let block = "";
  for (const sentence of text.split(sentenceEnd)) {
    block = block === "" ? sentence : `${block} ${sentence}`;
    while (block.length > limit) {
      const space = block.slice(0, limit).search(/\s\S*$/u);
      if (space <= 0) break;
      blocks.push(block.slice(0, space));
      block = block.slice(space + 1);
    }
    if (block.length >= size) {
      blocks.push(block);
      block = "";
    }
  }
  if (block !== "") blocks.push(block);
  return blocks;
}
