"""Build and test the arXiv source independently of the research archive."""
import gzip
import io
import os
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile

here = Path(__file__).resolve().parent
root = here.parent
inputs = """FortisWire.tex fortispreprint.cls fortisnet.pdf fortisshield.pdf measurements.tex
proofs.tex performance.tex architecture.tex experiments.tex wireguard-studies.tex
crossover.tex algorithm-sources.tex source-index.tex matrix/factors.tex matrix/tables.tex""".split()
source = (root / 'FortisWire.tex').read_text()
title = re.search(r'\\title\{([^}]+)\}', source)[1]
author = re.search(r'\\author\{([^\\}]+)', source)[1]
abstract = source.split(r'\begin{abstract}')[1].split(r'\end{abstract}')[0].strip()
# The arXiv abstract is plain text: a linked, cited name becomes "name (URL)", which arXiv turns into a link.
abstract = re.sub(r'\\href\{([^}]*)\}\{([^}]*)\}~\\cite\{[^}]*\}', r'\2 (\1)', abstract)
if not abstract.isascii() or '\\' in abstract or len(abstract) > 1920:
    raise ValueError('Review arXiv abstract formatting')
body = '\n'.join((root / name).read_text() for name in inputs if name.endswith('.tex'))
with tempfile.TemporaryDirectory() as tmp:
    build = Path(tmp)
    buf = io.BytesIO()
    with gzip.GzipFile(fileobj=buf, mode='wb', mtime=0) as stream:
        with tarfile.open(fileobj=stream, mode='w') as tar:
            for name in ['00README.json', *inputs]:
                data = ((here if name == '00README.json' else root) / name).read_bytes()
                entry = tarfile.TarInfo(name)
                entry.size = len(data)
                tar.addfile(entry, io.BytesIO(data))
    buf.seek(0)
    with tarfile.open(fileobj=buf, mode='r:gz') as tar:
        tar.extractall(build)  # Only the fixed filenames written above.
    env = dict(os.environ, TEXINPUTS='.:', TEXMFHOME=str(build / 'empty'))
    for _ in range(3):
        result = subprocess.run(['pdflatex', '-no-shell-escape', '-halt-on-error',
                                 '-interaction=nonstopmode', '-recorder', 'FortisWire.tex'],
                                cwd=build, env=env, stdout=subprocess.PIPE, text=True)
        if result.returncode:
            raise RuntimeError(result.stdout[-1600:])
    log = (build / 'FortisWire.log').read_text(errors='replace')
    issues = re.findall(r'^.*(?:Warning|Underfull|Overfull|Missing character|undefined references).*$', log, re.M)
    # Graphicx loads epstopdf even for PDF-only inputs. No conversion is used.
    issues = [line for line in issues if line != 'Package epstopdf Warning: Shell escape feature is not enabled.']
    if issues:
        raise RuntimeError('\n'.join(issues))
    pages = re.search(r'Output written on .*?\((\d+) pages', log)[1]
    figures = body.count(r'\captext{Figure ')
    tables = body.count(r'\captext{Table ')
    comments = f'{pages} pages, {figures} figures, {tables} tables. Project page: https://vpn.fortisnet.io'
    (here / 'FortisWire-arXiv.tar.gz').write_bytes(buf.getvalue())
    (root / 'FortisWire.pdf').write_bytes((build / 'FortisWire.pdf').read_bytes())
    (here / 'metadata.txt').write_text(
        f'Title\n{title}\n\nAuthors\n{author}\n\nAbstract\n{abstract}\n\n'
        f'Comments\n{comments}\n\nSuggested primary category\ncs.NI (Networking and Internet Architecture)\n')
    print(result.stdout.splitlines()[0], comments)
