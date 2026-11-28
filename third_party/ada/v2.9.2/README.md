# Ada v2.9.2: licence texts only

No Ada source file is in this repository. The node's URL parser,
`src/codec/url.{h,cpp}`, was derived from the URL parser of Ada **v2.9.2**
(`https://github.com/ada-url/ada`, `parse_url_impl<url_aggregator>` and the
`url_aggregator` buffer operations), which is licensed under MIT or
Apache-2.0. `LICENSE-MIT` and `LICENSE-APACHE` are copied from that tag and
go into every release.

The node does not use Ada's IDNA code or its Unicode tables: it refuses
internationalised domain names (`docs/compat-decisions.md#idna`).
