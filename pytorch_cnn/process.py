import argparse
from pathlib import Path

import numpy as np
import torch

from passwords import PASSWORD_LIST, find_best_passwords, read_password_list
from train import make_model


def load_model(model_path):
    checkpoint = torch.load(model_path, map_location="cpu", weights_only=True)
    model = make_model()
    model.load_state_dict(checkpoint["model_state_dict"])
    model.eval()
    return model, checkpoint["labels"]


def key_chances(model, path):
    spectrogram = torch.from_numpy(np.load(path))
    # the model wants the shape (1, 1, height, width)
    height, width = spectrogram.shape
    spectrogram = spectrogram.reshape(1, 1, height, width)
    chances = model(spectrogram).softmax(dim=1)
    return chances[0]


def predict(model, keys, path):
    chances = key_chances(model, path)
    best = chances.argmax().item()
    return keys[best], chances[best].item()


def sample_number(path):
    return int(path.stem.removeprefix("sample_"))


def main(spectrogram_folder, model_path):
    model, keys = load_model(model_path)
    files = sorted(spectrogram_folder.glob("sample_*.npy"), key=sample_number)

    text = ""
    presses = []
    with torch.inference_mode():
        for path in files:
            chances = key_chances(model, path)
            best = chances.argmax().item()
            text += keys[best]
            presses.append(chances.tolist())
            print(f"{path.name}: {keys[best]} ({chances[best]:.0%})")

    print(f"\nText from the model: {text}")

    passwords = read_password_list(PASSWORD_LIST, keys)
    guesses = find_best_passwords(presses, keys, passwords)
    print(f"Best password guesses: {', '.join(guesses)}")

    lines = [text, "", "Password guesses:"] + guesses
    text_file = spectrogram_folder.parent / "tekst.txt"
    text_file.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"Saved to {text_file}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Use mel spectrograms to guess which keys were pressed.")
    parser.add_argument("spectrograms", type=Path, help="Folder with the sample_*.npy files from gemSpec.py")
    parser.add_argument("model", type=Path, help="Saved model (.pt file)")
    args = parser.parse_args()

    main(args.spectrograms, args.model)
