# FortisWire submission guide

Use [FortisWire-arXiv.tar.gz](FortisWire-arXiv.tar.gz) for the [arXiv submission form](https://arxiv.org/submit). This is an unpublished submission candidate. The corresponding email appears in the PDF and its source.

## Author review

1. Confirm the byline, contact details and AI disclosure on the last page. Review the claims, proofs, quotations and measurements against the evidence. The [moderation policy](https://info.arxiv.org/help/moderation/index.html) describes author responsibility.
2. Review rights to the logo, quoted material and adapted class. The class retains its CC BY-SA 4.0 notice. Select an [article licence](https://info.arxiv.org/help/license/index.html) and accept the [submission agreement](https://info.arxiv.org/help/policies/submission_agreement.html) personally.
3. Consider depositing the separate research archive in a persistent repository after a redistribution review. If published, add the permanent identifier to the data statement and regenerate both bundles. The upload package deliberately omits experimental data, scripts and binaries.

## Submission and preview

Use the title, author, abstract and comments from [metadata.txt](metadata.txt). The suggested [category](https://arxiv.org/category_taxonomy) is cs.NI because the primary result concerns network packet processing. Check [endorsement](https://info.arxiv.org/help/endorsement.html) if prompted. Leave DOI and journal reference blank unless assigned.

Upload the single TeX archive. Select pdfLaTeX, TeX Live 2025 and FortisWire.tex as the main file. The small fortisnet.pdf and fortisshield.pdf are vector logos. References are inline. See the [TeX checklist](https://info.arxiv.org/help/submit_tex.html) and [build configuration](https://info.arxiv.org/help/00README.html).

Compare the server preview with [the local PDF](../FortisWire.pdf). Check the byline, Figure 1, the numbered equations, Figure 6, Table 10, the source links, references and margins after stamping. Confirm the server metadata before submission. Only the arXiv preview tests its actual processing environment.

## Rebuild from the Node checkout

Use Python 3.10 or newer with TeX Live 2025 on PATH. Run from the repository root.

~~~sh
python3 -B papers/verify.py
python3 -B papers/arxiv/prepare.py
sh papers/bundle.sh
~~~

The preparation script builds a fixed list of inputs, extracts the resulting archive into an empty directory and runs three pdfLaTeX passes with shell escape disabled. It checks compilation warnings and box diagnostics, allowing the expected notice about disabled EPS conversion. It replaces the PDF, upload archive and metadata after successful compilation. The final command packages the offline evidence separately.
