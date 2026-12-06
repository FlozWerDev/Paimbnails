#pragma once

namespace paimon::crash {

// True when the running mod version carries a beta tag (e.g. v1.3.0-beta.1).
bool isBetaBuild();

// Always true on beta builds; on stable releases follows "crash-reports-enable" (default true).
bool isCrashReportingEnabled();

// Applies the beta lock / one-time default-on migration for "crash-reports-enable".
void enforceCrashReportsPolicy();

// uploads geode's leftover crashlogs with their matching session logs.
void reportPendingCrashes();

} // namespace paimon::crash
