// crush_runner.hpp — execute a crushable-shim trial dataset through the
// same JSON crush facade used by the HTTP service.
#ifndef MEMBRANE_CRUSH_RUNNER_HPP
#define MEMBRANE_CRUSH_RUNNER_HPP

#include <string>

#include "trial_runner.hpp"

namespace membrane {

/// Locate data/trial_crush_shims.json via MEMBRANE_CRUSH_TRIAL_FILE,
/// MEMBRANE_TRIAL_FILE, MEMBRANE_DATA_DIR, ./data and /data in turn.
std::string locateCrushTrialFile();

/// Run a crush-trial dataset encoded as JSON text.
TrialReport runCrushTrialJson(const std::string& trialJson);

/// Read and run a crush-trial dataset file.
TrialReport runCrushTrialFile(const std::string& path);

}  // namespace membrane

#endif  // MEMBRANE_CRUSH_RUNNER_HPP
