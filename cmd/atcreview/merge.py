"""Merge a REDS Turbo PEFT adapter offline, then use the pinned GGML converter."""

import argparse
import gc
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from huggingface_hub import snapshot_download
from peft import (
    LoraConfig,
    get_peft_model,
    get_peft_model_state_dict,
    set_peft_model_state_dict,
)
from safetensors.torch import load_file
from transformers import WhisperFeatureExtractor, WhisperForConditionalGeneration

BASE = "openai/whisper-large-v3-turbo"
REVISION = "41f01f3fe87f28c78e2fbf8b568835947dd65ed9"


def merge(run, folder):
    adapter = run / "best"
    settings = json.loads((run / "settings.json").read_text())
    if (settings["base"], settings["revision"]) != (BASE, REVISION):
        raise ValueError("Expected the pinned REDS Whisper Turbo base")
    config = json.loads((adapter / "adapter_config.json").read_text())
    if (
        config["peft_type"] != "LORA"
        or set(config["target_modules"]) != {"q_proj", "v_proj"}
        or config["r"] != settings["rank"]
        or config["lora_alpha"] != settings["alpha"]
        or config.get("use_dora")
        or config.get("use_rslora")
        or config.get("rank_pattern")
        or config.get("alpha_pattern")
    ):
        raise ValueError("Incompatible adapter recipe")
    source = snapshot_download(
        BASE, revision=REVISION, allow_patterns=["*.json", "*.txt", "model.safetensors"]
    )
    base = WhisperForConditionalGeneration.from_pretrained(source, use_safetensors=True)
    model = get_peft_model(
        base,
        LoraConfig(
            r=settings["rank"],
            lora_alpha=settings["alpha"],
            target_modules=["q_proj", "v_proj"],
        ),
    )
    weights = load_file(adapter / "adapter_model.safetensors")
    if (
        weights.keys()
        != get_peft_model_state_dict(model, save_embedding_layers=False).keys()
    ):
        raise ValueError("Incomplete adapter")
    set_peft_model_state_dict(model, weights)
    merged = model.merge_and_unload(safe_merge=True)
    merged.save_pretrained(folder, safe_serialization=True)
    for name in ("vocab.json", "added_tokens.json"):
        shutil.copyfile(Path(source) / name, folder / name)
    filters = WhisperFeatureExtractor.from_pretrained(source).mel_filters
    assets = folder / "whisper/assets"
    assets.mkdir(parents=True)
    np.savez(assets / "mel_filters.npz", mel_128=filters.T.astype(np.float32))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument(
        "--converter",
        type=Path,
        default=Path("build/_deps/whisper_cpp-src/models/convert-h5-to-ggml.py"),
    )
    args = parser.parse_args()
    if args.output.exists() or not args.converter.is_file():
        parser.error("Choose a new output file and configure the REDS build first")
    with tempfile.TemporaryDirectory(dir=args.output.parent) as tmp:
        folder = Path(tmp)
        merge(args.run, folder)
        gc.collect()
        subprocess.run(
            [sys.executable, args.converter, folder, folder, folder], check=True
        )
        (folder / "ggml-model.bin").rename(args.output)


if __name__ == "__main__":
    main()
