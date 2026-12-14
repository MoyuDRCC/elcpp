// el_dock 内部共享序列化接缝（仅 src/dock/*.cpp 共用）。
#pragma once

#include "el/dock/model.h"
#include "json.h"

namespace el::dock {

struct DockSerializer {
    static bool load(const el::detail::JsonValue& root, DockModel& out);
};

}  // namespace el::dock
