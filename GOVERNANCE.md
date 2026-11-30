# Governance

How decisions are made in this repository, and who makes them.

## Maintainers

The maintainers are the members of the
[FortisNet organisation](https://github.com/FortisNet) with write access to
this repository. They review and merge changes, make releases and answer
security reports.

## How a change gets in

- `main` is protected. Every change to it, including urgent fixes, goes
  through a pull request. The author runs the local verification gate
  (`make verify`) and records the passing result in the pull request. A
  reviewer may run it again.
- A maintainer other than the author reviews it. Changes to authentication,
  storage, the HTTP and TLS code or the release build need particular care
  and are never merged on the author's word alone.
- Disagreements are settled by discussion on the pull request or issue. When
  that does not settle it, the maintainers decide.

## Releases

A numbered node release uses a tag on a commit already merged into
protected `main`. GitHub Actions builds it in `FortisNet/node` and signs
and publishes it after a maintainer reviews and approves the signing job.
[Node release guide](docs/releasing-node.md)

## Becoming a maintainer

Maintainers are added by the existing maintainers, from people whose
contributions have shown care with this kind of code. There is no formal
process yet; ask in an issue.

## Changing this document

By pull request, like everything else.
