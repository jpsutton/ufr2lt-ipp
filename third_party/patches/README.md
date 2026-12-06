# PAPPL 1.4.9 patches

`0001-multiple-document-jobs.patch` (Apache-2.0, like PAPPL; apply with `git apply`, done by
`../build-pappl.sh`). Each change exists because a spec requirement could not be met with
stock PAPPL:

| Change | Why |
|---|---|
| Multiple-document jobs: Create-Job + Send-Document x N, `last-document`, Close-Job; the job is processed once the last document arrived, all documents inside one processing run; `multiple-document-jobs-supported` = true; new `papplJobHasMoreDocuments()` | spec 03 / acceptance A7 (stock PAPPL rejects the second document) |
| `document-format-default` = `application/pdf` | spec 03 |
| Unsupported `document-format` answers `client-error-document-format-not-supported` and is also checked by Validate-Job (the check looked in the wrong attribute set) | acceptance A4 |
| `printer-state-reasons` enumeration included `door-open`; job reasons include `job-hold-until-specified` | PAPPL stopped its bit loop one bit too early; conformance + F8 |
| `offline-report` instead of the unregistered `offline` keyword | spec 03: registered keywords only |
| `/printers/<name>` accepted as an alias of the printer URI | spec 03 URI list |
| The local control socket (`/tmp/<app><uid>.sock`) is mode 0600 instead of world-writable | F12: no world-writable paths |
| `printer-state-reasons` use the severity-suffixed keywords (`cover-open-error`, `media-empty-error`, `toner-low-report`, …) and a new `marker-supply-missing-error` bit; `papplPrinterSetDeviceStopped()` stops the printer without the `paused` reason | spec 06 required IPP mapping (amendment 5) |
| Restoring saved jobs no longer duplicates `job-name` | state restore (D6) |

Everything else (IPP server, web UI, queue, state file) is stock PAPPL.
