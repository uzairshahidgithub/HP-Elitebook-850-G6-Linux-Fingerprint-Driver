# Product

<!-- impeccable:product-schema 1 -->

## Platform

adaptive

## Stack

GTK4 with Libadwaita, confirmed by the user.

## Users

Linux laptop users who need a dependable way to check their fingerprint reader, enroll a finger for their signed-in account, and review or remove enrolled fingers.

## Product Purpose

Fingerprint Driver Hardware is a small desktop application for fingerprint health checks and guided enrollment. Success means the user can confirm that the detected sensor and `fprintd` path are functioning, enroll with clear scan guidance, and see that the enrollment is available to normal Linux authentication clients.

## Positioning

The app emphasizes actionable sensor and service diagnostics alongside the standard `fprintd` enrollment flow, instead of maintaining a separate fingerprint database.

## Operating Context

The app and this repository's native libfprint TOD driver are delivered together as a single `.deb` or `.rpm` package. The package replaces the prior standalone driver package. The app operates for the signed-in user through the system `fprintd` D-Bus service. GNOME, PAM, and other supported clients use the same enrollment held by the sensor/driver stack.

## Capabilities and Constraints

- Inspect `fprintd` availability, device discovery, device properties, enrollment state, and whether the device can be claimed and released.
- Guide enrollment through `fprintd` signals, retries, and the driver's reported enrollment stages; do not claim to tune sample capture below the driver's API.
- List, verify, and delete fingerprints for the signed-in account through `fprintd`.
- Confirm a successful enrollment by re-reading the enrolled finger list for the signed-in account.
- Draw a transparent fingerprint guide that turns green while `fprintd` reports live finger contact, and retain green markers for accepted scan stages; the standard API does not provide raw images or sensor contact coordinates.
- Always collect private, local operation timings, stage counts, retry counts, and outcomes without collecting images, templates, finger labels, or account names. These are service metrics, not biometric match-accuracy measurements.
- Translate common system-bus failures into next steps, reconnect on future actions after bus restarts, and show reader-release failures.
- Fingerprints are enrolled directly into the normal system store; there is no separate GNOME fingerprint database or import step.
- The user approved hiding GNOME's direct enrollment interface while allowing other `fprintd` clients to remain usable. The inspected GNOME version exposes no supported per-panel setting; this standalone package cannot safely hide only fingerprint enrollment, so it must disclose that GNOME remains available.
- App behavior depends on the installed fprintd/libfprint stack and the capabilities of the attached sensor. Tudor probe-only devices remain unsupported for enrollment until the driver implements capture.

## Evidence on Hand

- Existing driver source and release artifacts in this repository.
- README reports live protocol and service testing on one Synaptics Validity `06CB:00B7` reader; interactive touch enrollment is not yet verified there, and Tudor hardware is not attached.
- A GTK4/Libadwaita app is bundled with the TOD module and integration files in a combined `.deb`/`.rpm` package. The previous standalone driver is declared for replacement. Build and helper tests pass; real touch enrollment has not been verified on attached hardware.

## Product Principles

- Show concrete health evidence and explain failures in terms users can act on.
- Use the standard fprintd/libfprint enrollment path so enrollments remain usable by system authentication.
- Never imply that scans or templates can be imported from an app-owned cache into GNOME.
- Keep destructive fingerprint removal explicit and scoped to the signed-in user.
- Distinguish working hardware from devices that are only identified or probed.
