#pragma once

namespace fortis::app {
/** Export version-one catalog records from a disposable copy of a store.
 * Opens the copy exclusively and may perform normal KV recovery on it. */
int ExportPeerCatalog(const char* directory);
}  // namespace fortis::app
