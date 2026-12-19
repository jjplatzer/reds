"""Offline representation learning. Only anonymous motion arrays cross stdin."""
import json
import sys

import torch
from torch import nn
from torch.nn import functional as F


class Encoder(nn.Module):
    def __init__(self):
        super().__init__()
        self.stem = nn.Conv1d(14, 16, 1)
        self.blocks = nn.ModuleList(
            nn.Conv1d(16, 16, 3, dilation=d, padding=d) for d in (1, 2, 4)
        )
        self.project = nn.Conv1d(16, 2, 1)
        self.decode = nn.Conv1d(2, 6, 1)

    def forward(self, x, valid):
        # Mask after every layer so padding cannot feed back into short tracks.
        h = F.silu(self.stem(x)) * valid
        for block in self.blocks:
            h = (h + F.silu(block(h))) * valid
        z = self.project(h) * valid
        mean = z.sum(2) / valid.sum(2)
        peak = z.masked_fill(~valid, -torch.inf).amax(2)
        return torch.cat((mean, peak), 1), self.decode(z)


def batch(rows):
    x = nn.utils.rnn.pad_sequence(
        [torch.tensor(row, dtype=torch.float32) for row in rows], batch_first=True
    ).transpose(1, 2).contiguous()
    lengths = torch.tensor([len(row) for row in rows])
    return x, (torch.arange(x.size(2)) < lengths[:, None]).unsqueeze(1)


def objective(model, x, valid, contrast):
    # Hide one observation, preserving elapsed time and the missing-data flag.
    known = x[:, 6:12].bool()
    # Do not select an empty first row when reported speed is missing.
    candidates = valid & known.any(1, keepdim=True)
    mask = torch.rand_like(x[:, :1]).masked_fill(~candidates, -1)
    index = mask.argmax(2, keepdim=True)
    mask = torch.zeros_like(valid).scatter_(2, index, True)
    view = x.clone()
    view[:, :6].masked_fill_(mask, 0)
    view[:, 13:] = mask
    _, pred = model(view, valid)
    selected = known & mask
    loss = F.smooth_l1_loss(pred, x[:, :6], reduction="none")
    reconstruction = (loss * selected).sum() / selected.sum().clamp_min(1)
    if not contrast:
        return reconstruction
    # Two independent noisy views of the same fragment form a positive pair.
    views = x.repeat(2, 1, 1)
    views[:, :6] += .04 * torch.randn_like(views[:, :6]) * known.repeat(2, 1, 1)
    z, _ = model(views, valid.repeat(2, 1, 1))
    a, b = F.normalize(z, dim=1).chunk(2)
    logits = a @ b.T / .2
    target = torch.arange(len(x))
    return reconstruction + .05 * (F.cross_entropy(logits, target) +
                                    F.cross_entropy(logits.T, target))


def experiment(train, query, seed, contrast):
    torch.manual_seed(seed)
    model = Encoder()
    opt = torch.optim.AdamW(model.parameters(), lr=.003)
    x, valid = train
    with torch.no_grad():
        raw = model(*query)[0].tolist()
    for _ in range(8):
        for ids in torch.randperm(len(x)).split(256):
            opt.zero_grad(set_to_none=True)
            loss = objective(model, x[ids], valid[ids], contrast)
            loss.backward()
            opt.step()
    with torch.no_grad():
        return raw, model(*query)[0].tolist()


if __name__ == "__main__":
    torch.set_num_threads(2)
    torch.use_deterministic_algorithms(True)
    train, query = map(batch, json.load(sys.stdin))
    out = {}
    for seed in (17, 29, 43):
        raw, trained = experiment(train, query, seed, True)
        out[f"random-{seed}"] = raw
        out[f"joint-{seed}"] = trained
    out["masked-17"] = experiment(train, query, 17, False)[1]
    json.dump(out, sys.stdout, allow_nan=False)
