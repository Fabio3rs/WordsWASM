"""Trains the network of sieve/neural_ranker.cpp on lattices written by
`parsers_crf lattices` and stores it as the image that file reads.

Only training needs Python and PyTorch. Hashes and candidate fields come ready
from C++, so nothing here has to agree with it except the arithmetic.
"""

import argparse
import math
import struct
import time

import numpy
import torch
from torch import nn
from torch.nn import functional

FORMAT_VERSION = 1
INPUT_VERSION = 1  # neural::input_version
FIELD_VALUES = 32
BUCKETS = 2048  # neural::default_buckets


class Lattices:
    """Sentences of one file, kept flat: sentence -> words -> readings."""

    def __init__(self, path, device):
        data = numpy.fromfile(path, numpy.uint8)
        counts = data[:40].view("<u8").astype(int)
        self.sentences, words, readings, slots, self.fields = counts
        position = 40

        def take(kind, *shape):
            nonlocal position
            size = int(numpy.prod(shape)) * numpy.dtype(kind).itemsize
            part = data[position : position + size].tobytes()
            position += size
            array = numpy.frombuffer(part, kind).reshape(shape).astype(numpy.int64)
            return torch.from_numpy(array).to(device)

        self.first_word = take("<u8", self.sentences + 1)
        self.first_reading = take("<u8", words + 1)
        self.annotated = take("u1", words).bool()
        self.form = take("<u2", words, slots).to(torch.int32)
        self.field = take("u1", readings, self.fields).to(torch.int32)
        self.lemma = take("<u2", readings, slots).to(torch.int32)
        self.right = take("u1", readings).bool()
        assert position == len(data), f"{path} has another layout"
        self.length = (self.first_word[1:] - self.first_word[:-1]).cpu()

    def batches(self, words, shuffle):
        """Sentences of similar length together, about `words` words each."""
        noise = torch.rand(self.sentences) * 4 if shuffle else 0
        order = torch.argsort(self.length + noise)
        result, begin = [], 0
        for index, length in enumerate(self.length[order].tolist()):
            count = index - begin
            if count and ((count + 1) * length > words or count >= words // 4):
                result.append(order[begin:index])
                begin = index
        result.append(order[begin:])
        if shuffle:
            result = [result[i] for i in torch.randperm(len(result))]
        return result


def spans(first, count):
    """The numbers of several ranges, and which range each belongs to."""
    owner = torch.repeat_interleave(torch.arange(len(count), device=count.device), count)
    start = torch.cumsum(count, 0) - count
    return first[owner] + torch.arange(len(owner), device=count.device) - start[owner], owner


class Layer(nn.Module):
    def __init__(self, options):
        super().__init__()
        width = options.width
        self.heads, self.reach, self.window = options.heads, options.reach, options.window
        self.positions = nn.Parameter(torch.zeros(options.heads, 2 * options.reach + 1))
        self.before_attention = nn.LayerNorm(width)
        self.projections = nn.Linear(width, 3 * width)
        self.merge = nn.Linear(width, width)
        self.before_hidden = nn.LayerNorm(width)
        self.widen = nn.Linear(width, options.hidden)
        self.narrow = nn.Linear(options.hidden, width)
        self.drop = nn.Dropout(options.dropout)

    def forward(self, words, present):
        batch, length, width = words.shape
        place = torch.arange(length, device=words.device)
        offset = place[None] - place[:, None]
        bias = self.positions[:, offset.clamp(-self.reach, self.reach) + self.reach]
        visible = (offset.abs() <= self.window) & present[:, None] | (offset == 0)
        mask = bias[None].masked_fill(~visible[:, None], -math.inf)
        queries, keys, values = (
            part.view(batch, length, self.heads, -1).transpose(1, 2)
            for part in self.projections(self.before_attention(words)).chunk(3, -1)
        )
        scores = queries @ keys.transpose(2, 3) / math.sqrt(keys.shape[-1]) + mask
        seen = self.drop(scores.softmax(-1)) @ values
        words = words + self.drop(self.merge(seen.transpose(1, 2).reshape(batch, length, width)))
        hidden = self.drop(functional.relu(self.widen(self.before_hidden(words))))
        return words + self.drop(self.narrow(hidden))


class Network(nn.Module):
    def __init__(self, options, fields):
        super().__init__()
        width, text = options.width, options.text_width
        self.options, self.field_count = options, fields
        self.fields = nn.Embedding(fields * FIELD_VALUES, width)
        self.text = nn.Embedding(BUCKETS, text, padding_idx=0)
        self.lemma = nn.Linear(text, width, bias=False)
        self.form = nn.Linear(text, width, bias=False)
        self.candidate_norm = nn.LayerNorm(width)
        self.candidate_widen = nn.Linear(width, width)
        self.candidate_narrow = nn.Linear(width, width)
        self.token = nn.Linear(3 * width, width)
        self.token_norm = nn.LayerNorm(width)
        self.layers = nn.ModuleList(Layer(options) for _ in range(options.layers))
        self.score_hidden = nn.Linear(3 * width, width)
        self.score = nn.Linear(width, 1)
        self.drop = nn.Dropout(options.dropout)
        nn.init.normal_(self.fields.weight, std=0.2)
        nn.init.normal_(self.text.weight, std=0.1)
        with torch.no_grad():
            self.text.weight[0] = 0

    # The table is kept 8 times larger than what it adds, which suits the step
    # size of the optimizer; `write_image` divides it.
    text_scale = 8.0

    def spelling(self, slots):
        total = self.text(slots).sum(1) / self.text_scale
        if self.training:  # sometimes the word is unknown
            total = total * (torch.rand(len(total), 1, device=total.device) > self.options.unknown)
        return total

    def forward(self, data, sentences):
        """Scores of the readings, their places and their words' places."""
        lengths = data.first_word[sentences + 1] - data.first_word[sentences]
        words, sentence = spans(data.first_word[sentences], lengths)
        count = data.first_reading[words + 1] - data.first_reading[words]
        places, word = spans(data.first_reading[words], count)
        width = self.options.width
        base = torch.arange(self.field_count, device=words.device) * FIELD_VALUES
        reading = self.fields(data.field[places] + base).sum(1)
        reading = reading + self.lemma(self.spelling(data.lemma[places]))
        hidden = self.drop(functional.relu(self.candidate_widen(self.candidate_norm(reading))))
        reading = reading + self.candidate_narrow(hidden)
        mean = reading.new_zeros(len(words), width).index_add(0, word, reading) / count[:, None]
        highest = reading.new_full((len(words), width), -math.inf).scatter_reduce(
            0, word[:, None].expand_as(reading), reading, "amax"
        )
        form = self.form(self.spelling(data.form[words]))
        token = self.token_norm(functional.relu(self.token(torch.cat([mean, highest, form], 1))))

        length = int(lengths.max())
        column = torch.arange(len(words), device=words.device) - (
            torch.cumsum(lengths, 0) - lengths
        )[sentence]
        present = torch.arange(length, device=words.device)[None] < lengths[:, None]
        padded = token.new_zeros(len(sentences), length, width)
        padded[sentence, column] = self.drop(token)
        for layer in self.layers:
            padded = layer(padded, present)
        context = (self.drop(padded[sentence, column]) + token)[word]
        joined = torch.cat([context, reading, context * reading], 1)
        score = self.score(self.drop(functional.relu(self.score_hidden(joined))))
        return score.squeeze(1), places, words, word


def log_total(scores, word, count):
    highest = scores.new_full((count,), -math.inf).scatter_reduce(0, word, scores.detach(), "amax")
    total = scores.new_zeros(count).index_add(0, word, torch.exp(scores - highest[word]))
    return highest + torch.log(total)


def loss_of(network, data, sentences):
    with torch.autocast(data.form.device.type, torch.bfloat16):
        scores, places, words, word = network(data, sentences)
    scores = scores.float()
    known = data.annotated[words]
    right = data.right[places]
    # Several readings may be right: their probabilities add up.
    chosen = torch.where(right, scores, -1.0e4)
    lost = log_total(scores, word, len(words)) - log_total(chosen, word, len(words))
    return lost[known].sum() / max(1, len(sentences)) / 8


@torch.no_grad()
def log_probabilities(network, data):
    network.eval()
    result = torch.empty(len(data.right), device=data.right.device)
    for sentences in data.batches(4000, False):
        scores, places, words, word = network(data, sentences.to(data.right.device))
        result[places] = scores - log_total(scores, word, len(words))[word]
    return result


def accuracy(data, scores):
    """Share of annotated words whose best reading is right."""
    count = data.first_reading[1:] - data.first_reading[:-1]
    _, word = spans(data.first_reading[:-1], count)
    best = scores.new_full((len(count),), -math.inf).scatter_reduce(0, word, scores, "amax")
    hit = scores.new_zeros(len(count)).index_add(
        0, word, ((scores == best[word]) & data.right).float()
    )
    return 100 * (hit[data.annotated] > 0).float().mean().item()


def write_image(network, path, sources):
    options = network.options
    image = bytearray(b"WWNR\r\n\x1a\n" + struct.pack("<HH", 500, 500))

    def varint(value):
        while value > 0x7F:
            image.append(value & 0x7F | 0x80)
            value >>= 7
        image.append(value)

    def vector(values):
        image.extend(values.detach().cpu().numpy().astype("<f4").tobytes())

    def matrix(values):
        values = values.detach().cpu().numpy()
        for row in values:
            scale = max(float(numpy.abs(row).max()) / 127, 1.0e-12)
            image.extend(struct.pack("<f", scale))
            image.extend(numpy.rint(row / scale).astype(numpy.int8).tobytes())

    def linear(layer):
        matrix(layer.weight)
        if layer.bias is not None:
            vector(layer.bias)

    def norm(layer):
        vector(layer.weight)
        vector(layer.bias)

    header = [FORMAT_VERSION, INPUT_VERSION, options.width, options.heads, options.layers]
    header += [options.hidden, options.text_width, BUCKETS, options.reach, options.window]
    for value in header + [len(sources)]:
        varint(value)
    for source in sources:
        varint(len(source.encode()))
        image.extend(source.encode())
    matrix(network.fields.weight)
    matrix(network.text.weight / network.text_scale)
    linear(network.lemma)
    linear(network.form)
    norm(network.candidate_norm)
    linear(network.candidate_widen)
    linear(network.candidate_narrow)
    linear(network.token)
    norm(network.token_norm)
    for layer in network.layers:
        vector(layer.positions.flatten())
        norm(layer.before_attention)
        linear(layer.projections)
        linear(layer.merge)
        norm(layer.before_hidden)
        linear(layer.widen)
        linear(layer.narrow)
    linear(network.score_hidden)
    linear(network.score)
    with open(path, "wb") as output:
        output.write(image)
    return len(image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    add = parser.add_argument
    add("--train", required=True, help="whole sentences")
    add("--fragments", nargs="*", default=[], help="short pieces, one file per epoch in turn")
    add("--held-out", nargs="*", default=[], help="only reported, never trained on")
    add("--source", nargs="*", default=[], help="names stored for attribution")
    add("--out", required=True)
    add("--epochs", type=int, default=16)
    add("--rate", type=float, default=2.0e-3)
    add("--dropout", type=float, default=0.2)
    add("--unknown", type=float, default=0.4, help="share of spellings hidden in training")
    add("--words", type=int, default=1700, help="words per step")
    add("--width", type=int, default=64)
    add("--heads", type=int, default=4)
    add("--layers", type=int, default=2)
    add("--hidden", type=int, default=128)
    add("--text-width", type=int, default=24)
    add("--reach", type=int, default=8)
    add("--window", type=int, default=32)
    add("--seed", type=int, default=1)
    options = parser.parse_args()
    device = "cuda" if torch.cuda.is_available() else "cpu"
    torch.manual_seed(options.seed)
    whole = Lattices(options.train, device)
    pieces = [Lattices(path, device) for path in options.fragments]
    network = Network(options, whole.fields).to(device)
    optimizer = torch.optim.AdamW(
        network.parameters(), lr=options.rate, weight_decay=0.02, betas=(0.9, 0.98)
    )
    steps = len(whole.batches(options.words, True))
    steps += len(pieces[0].batches(options.words, True)) if pieces else 0
    total = steps * options.epochs

    def rate(step):
        cosine = 0.5 * (1 + math.cos(math.pi * min(1, step / total)))
        return min(1, (step + 1) / 300) * max(0.02, cosine)

    schedule = torch.optim.lr_scheduler.LambdaLR(optimizer, rate)
    begin = time.time()
    for epoch in range(options.epochs):
        network.train()
        work = [(whole, batch) for batch in whole.batches(options.words, True)]
        if pieces:
            piece = pieces[epoch % len(pieces)]
            work += [(piece, batch) for batch in piece.batches(options.words, True)]
        lost = torch.zeros((), device=device)
        for index in torch.randperm(len(work)).tolist():
            data, sentences = work[index]
            loss = loss_of(network, data, sentences.to(device))
            optimizer.zero_grad(set_to_none=True)
            loss.backward()
            nn.utils.clip_grad_norm_(network.parameters(), 1.0)
            optimizer.step()
            schedule.step()
            lost += loss.detach()
        print(f"epoch {epoch + 1}: loss {lost.item() / len(work):.3f}, {time.time() - begin:.0f} s", flush=True)
    for path in options.held_out:
        data = Lattices(path, device)
        print(f"{path}: {accuracy(data, log_probabilities(network, data)):.1f}%")
    size = write_image(network, options.out, options.source)
    weights = sum(part.numel() for part in network.parameters())
    print(f"{weights} weights, {size} bytes -> {options.out}")


if __name__ == "__main__":
    main()
