import math
from pathlib import Path

PASSWORD_LIST = Path(__file__).parent / "wordlists" / "10k-most-common.txt"


def read_password_list(path, keys):
    passwords = []
    with path.open(encoding="utf-8", errors="ignore") as file:
        for line in file:
            password = line.strip().lower()
            if password == "":
                continue
            if all(letter in keys for letter in password):
                passwords.append(password)

    return passwords


def score_password(presses, password, keys):
    # log so we can add instead of multiply
    score = 0
    for i in range(len(password)):
        key_number = keys.index(password[i])
        chance = presses[i][key_number]
        score += math.log(max(chance, 1e-9))
    return score


def find_best_passwords(presses, keys, passwords, count=10):
    scores = []
    for password in passwords:
        if len(password) == len(presses):
            score = score_password(presses, password, keys)
            scores.append((score, password))

    scores.sort(reverse=True)

    best_passwords = []
    for score, password in scores[:count]:
        best_passwords.append(password)
    return best_passwords
