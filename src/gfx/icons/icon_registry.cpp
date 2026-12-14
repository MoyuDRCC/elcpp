// 图标注册表：把各分类表串成一次查找。表顺序只影响遍历顺序，不影响查找语义。
#include "icon_layers.h"

#include <cwchar>

namespace el::detail {
namespace {

const IconTable* const kTables[] = {
    &kBasicIcons,
    &kNavIcons,
    &kStatusIcons,
    &kLayoutIcons,
    &kFileIcons,
    &kActionIcons,
    &kDevIcons,
    &kMediaIcons,
    &kAccountIcons,
};

}  // namespace

bool lookupIconLayers(const wchar_t* name, IconLayers* out) {
    if (name == nullptr || out == nullptr) return false;
    for (const IconTable* table : kTables) {
        for (std::size_t i = 0; i < table->count; ++i) {
            if (std::wcscmp(table->defs[i].name, name) == 0) {
                table->defs[i].build(*out);
                return true;
            }
        }
    }
    return false;
}

}  // namespace el::detail
