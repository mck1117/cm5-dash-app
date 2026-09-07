#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace app
{

struct ValidationResult
{
    // Non-empty means the config must not be built -- something in it would throw out of
    // buildDashState() (a missing/mistyped key at one of the .at() call sites the builder
    // walks through).
    std::vector<std::string> errors;

    // Safe to build despite these (an unknown gauge type, an unresolvable channel name --
    // unresolvable channels aren't checked here at all, since that needs a live
    // ChannelManager; they already render as "CHANNEL NOT FOUND").
    std::vector<std::string> warnings;

    bool ok() const { return errors.empty(); }
};

// Pure, structural check of a parsed config: does every required key the builder assumes via
// json::at() actually exist, with a plausible type? Never touches the filesystem, a
// ChannelManager, or any other live state, so it is safe to run on a config that hasn't been
// applied yet -- and cheap enough to run on every reload attempt.
//
// This is deliberately not schema validation: it mirrors the specific .at() call sites in the
// builder (src/app/dash_state.cpp and the classes it constructs), not config.schema.json. The
// schema is hand-maintained with additionalProperties:false throughout, so validating against
// it here would mean a legitimate new key added in code but not yet reflected in the schema
// makes the dash refuse an otherwise-valid config.
ValidationResult validate(const nlohmann::json& config);

} // namespace app
