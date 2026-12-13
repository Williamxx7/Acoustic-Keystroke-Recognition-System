import argparse
from pathlib import Path

import numpy as np
import torch

from train import make_model


def load_model(model_path):
    checkpoint = torch.load(model_path, map_location="cpu", weights_only=True)
    model = make_model()
    model.load_state_dict(checkpoint["model_state_dict"])
    model.eval()
    return model, checkpoint["labels"]


def predict(model, labels, path):
    spectrogram = torch.from_numpy(np.load(path)).unsqueeze(0).unsqueeze(0)
    probabilities = model(spectrogram).softmax(dim=1)[0]
    best = probabilities.argmax().item()
    return labels[best], probabilities[best].item()


def main(spectrogram_folder, model_path):
    model, labels = load_model(model_path)
    files = sorted(
        spectrogram_folder.glob("sample_*.npy"),
        key=lambda path: int(path.stem.removeprefix("sample_")),
    )

    text = ""
    with torch.inference_mode():
        for path in files:
            key, probability = predict(model, labels, path)
            text += key
            print(f"{path.name}: {key} ({probability:.0%})")

    print(f"\nText from the model: {text}")

    text_file = spectrogram_folder.parent / "tekst.txt"
    text_file.write_text(text + "\n", encoding="utf-8")
    print(f"Saved to {text_file}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Use mel spectrograms to guess which keys were pressed.")
    parser.add_argument("spectrograms", type=Path, help="Folder with the sample_*.npy files from gemSpec.py")
    parser.add_argument("model", type=Path, help="Saved model (.pt file)")
    args = parser.parse_args()

    main(args.spectrograms, args.model)
