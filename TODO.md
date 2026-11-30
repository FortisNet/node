# Node and Node OS backlog

The immediate priority is a stable, easy-to-update Node OS and node that
serve FortisWallet. The current architecture plans cover
[wallet continuity and recovery](https://github.com/FortisNet/node-os/blob/main/docs/wallet-recovery-plan.md)
and [provider independence and data evidence](docs/provider-evidence-plan.md).

## Deferred network and platform work

- [ ] **Node identity on the wire.** Integrate the versioned key service
  channel with compatible node releases. Specify signed endpoint and
  capability records, expiry, rotation and deactivation. Publish
  verification vectors and exercise the design with independently
  operated discovery entry points. Evaluate a DHT when deployment
  experience shows the simpler approach needs it.
- [ ] **Production enrollment and deployment.** Validate mobile
  attestation on real devices and define operator-managed desktop and
  independent-client access. Provide a public deployment profile with
  explicit per-service policy and test a reduced-privilege container
  profile. Document NAT, IPv6 and certificate options for operators
  without a public IPv4 address. Validate the VM image on cloud hosts,
  then decide which additional boot images to support.
- [ ] **Publish build provenance and an SBOM.** Attach a build provenance
  attestation and a machine-readable software bill of materials to each
  x86-64 and ARM64 release binary. Bind the attestation to the exact
  binary digest and source commit, list the dependencies shipped in the
  binary, and document how to verify the published artifacts.
- [ ] **Release trust and distribution.** Publish native node builds and
  independent rebuild checks for both shipped architectures. Plan
  expiring update metadata for every supported
  index format, threshold root rotation and independently operated
  mirrors. Publish numbered node releases and define a Node OS base-image
  patch and replacement strategy.
- [ ] **Independent network pilot.** After endpoint identity and discovery
  ship, run nodes with separate operators and test loss of a node,
  bootstrap source and shared upstream. Keep reproduction instructions,
  resource budgets, and recovery measurements with the pilot.
- [ ] **Optional workloads.** Decide whether and how to package the
  sandbox broker after the wallet-serving profile is stable. Keep workload
  execution local and separately scoped until it has its own threat model.

Track deployment and capability claims in the relevant repository's
operating docs. Use source constants and release configuration for limits
and defaults. Add dates and build IDs to measured results.

## Deferred maintenance

- [ ] Add portable synthetic or licensed feeds to exercise the full news pipeline.
- [ ] Decide which Unikraft build paths to publish and support.
- [ ] Update historical compatibility wording where it obscures the current
  contract and preserve the fixtures that exercise supported client behavior.
