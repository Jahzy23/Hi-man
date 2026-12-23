// Trampoline hooks, with all-or-nothing installation.
//
// MinHook keeps the original bytes; this wrapper adds the part that matters
// for a tool that installs several hooks at once: if any one of them fails,
// every hook installed so far in the same batch is removed again, so the
// process is never left half-patched. Initialisation failure and normal
// shutdown run the same teardown path.
#pragma once

#include <string>
#include <vector>

namespace ron::hooks {

// Initialises MinHook. Reference counted; every Initialise needs an Uninitialise.
bool Initialise(std::string* outError);
void Uninitialise();

// A batch of hooks that are installed together or not at all.
class HookBatch {
  public:
    HookBatch() = default;
    ~HookBatch();

    HookBatch(const HookBatch&) = delete;
    HookBatch& operator=(const HookBatch&) = delete;

    // Creates a hook but does not enable it yet.
    // name is used only in log messages.
    bool Add(const char* name, void* target, void* detour, void** outOriginal, std::string* outError);

    // Enables every hook added so far. On failure, removes all of them and
    // returns false.
    bool EnableAll(std::string* outError);

    // Disables and removes every hook. Safe to call more than once, and called
    // by the destructor.
    void RemoveAll();

    bool IsEnabled() const { return enabled_; }
    std::size_t Count() const { return entries_.size(); }

  private:
    struct Entry {
        std::string name;
        void* target = nullptr;
    };
    std::vector<Entry> entries_;
    bool enabled_ = false;
};

}  // namespace ron::hooks
