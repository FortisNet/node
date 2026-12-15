"""Run with python3 -B verify.py in the checkout or the extracted source archive."""
import csv
import hashlib
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def require(ok, message):
    if not ok:
        raise ValueError(message)


def run(script, *args):
    return subprocess.check_output([sys.executable, "-B", script, *args], cwd=HERE, text=True)


def verify():
    manifest = HERE / "SHA256SUMS"
    if manifest.is_file():
        for line in manifest.read_text().splitlines():
            digest, path = line.split("  ", 1)
            require(hashlib.sha256((HERE/path).read_bytes()).hexdigest() == digest, path)
    run("analyse.py", "--check")
    for name, target in (("report", "tables"), ("factors", "factors")):
        expected = (HERE / "matrix" / (target+".tex")).read_text()
        require(run("matrix/"+name+".py") == expected, "stale "+target)
    print(run("matrix/offload.py").strip())
    print(run("matrix/native.py").strip())
    print(run("check_models.py").strip())
    with (HERE/"quotation-audit.csv").open() as stream:
        audit = list(csv.DictReader(stream))
    actual = []
    for file, start in (("wireguard-studies.tex", 19), ("algorithm-sources.tex", 23)):
        for n, line in enumerate((HERE/file).read_text().splitlines(), 1):
            if line.startswith(r"\section{"):
                start += 1
            for phrase in re.findall("“(.*?)”", line):
                digest = hashlib.sha256(" ".join(phrase.split()).encode()).hexdigest()
                actual.append((str(start), file, str(n), digest))
    require(len(actual) == 54 and actual == [(q["section"], q["file"], q["line"], q["excerpt_sha256"])
                                              for q in audit], "quotation ledger mismatch")
    print("Verified all numerical exhibits and 54 quotation fingerprints.")


if __name__ == "__main__":
    verify()
