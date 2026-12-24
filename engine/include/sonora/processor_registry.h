// Static registry of Processor factories.
//   SONORA_REGISTER("sonora.eq8", Eq8, "EQ", "Pro EQ 8", false);   // in one .cpp, at namespace scope
//   auto p = sonora::ProcessorRegistry::create("sonora.eq8");
// NOTE: registration objects live in static libraries; libsonora links sonora_dsp with
// --whole-archive so they are not dropped by the linker.
#pragma once
#include <memory>
#include <string>
#include <vector>
#include "processor.h"

namespace sonora {

struct ProcessorDesc {
  std::string id, category, displayName;
  bool isInstrument;
  std::unique_ptr<Processor> (*factory)();
};

class ProcessorRegistry {
 public:
  static std::vector<ProcessorDesc>& entries() { static std::vector<ProcessorDesc> v; return v; }
  static bool add(ProcessorDesc d) { entries().push_back(std::move(d)); return true; }
  static const std::vector<ProcessorDesc>& list() { return entries(); }
  static const ProcessorDesc* find(const std::string& id) {
    for (auto& d : entries()) if (d.id == id) return &d;
    return nullptr;
  }
  // For ids that are not compiled in (hosted plugins): gets every id without a factory; returns nullptr if not its own.
  using DynamicFactory = std::unique_ptr<Processor> (*)(const std::string& id);
  static DynamicFactory& dynamicFactory() { static DynamicFactory f = nullptr; return f; }
  static std::unique_ptr<Processor> create(const std::string& id) {
    auto* d = find(id);
    if (d && d->factory) return d->factory();
    return dynamicFactory() ? dynamicFactory()(id) : nullptr;
  }
};

}  // namespace sonora

#define SONORA_REG_CAT2(a, b) a##b
#define SONORA_REG_CAT(a, b) SONORA_REG_CAT2(a, b)
#define SONORA_REGISTER(id, Class, category, displayName, isInstrument)                         \
  static const bool SONORA_REG_CAT(sonora_reg_, __LINE__) = ::sonora::ProcessorRegistry::add(  \
      {id, category, displayName, isInstrument,                                                \
       []() -> std::unique_ptr<::sonora::Processor> { return std::unique_ptr<::sonora::Processor>(new Class()); }})
