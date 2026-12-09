// trial_runner.hpp — execute the bundled "raise one post, unload another"
// trial dataset through the same JSON solver facade used by the service.
#ifndef MEMBRANE_TRIAL_RUNNER_HPP
#define MEMBRANE_TRIAL_RUNNER_HPP

#include <string>

namespace membrane {

struct TrialReport {
    int http_status = 200;  // 404 if dataset missing, 400 if malformed
    std::string body;       // JSON report (cases, responses, check results)
    bool all_checks_passed = false;
};

/// Locate data/trial_raise_unload.json via MEMBRANE_TRIAL_FILE,
/// MEMBRANE_DATA_DIR, ./data and /data in turn.
std::string locateTrialFile();

/// Run a trial dataset encoded as JSON text.
TrialReport runTrialJson(const std::string& trialJson);

/// Read and run a trial dataset file.
TrialReport runTrialFile(const std::string& path);

}  // namespace membrane

#endif  // MEMBRANE_TRIAL_RUNNER_HPP
