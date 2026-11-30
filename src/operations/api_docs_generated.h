#pragma once
#include <stddef.h>
namespace fortis::operations {

extern const char kApiDocsHtml[];
extern const size_t kApiDocsHtmlLength;
extern const char kApiDocsYaml[];
extern const size_t kApiDocsYamlLength;

struct ApiExplorerAsset {
  const char* path;
  const char* content_type;
  const char* body;
  size_t length;
};
extern const ApiExplorerAsset kApiExplorerAssets[];
extern const size_t kApiExplorerAssetCount;

}  // namespace fortis::operations
