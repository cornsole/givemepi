# ROADMAP

Phase 0

[x] Project

[x] CMake

[x] Logger Foundation and Resume Diagnostics (PR-0034)

[x] Config

[x] CLI Help, Unknown Option Rejection, and Usage Exit Status (PR-0033)

[x] CI Automation

[x] Tag-Gated Source Release Workflow (PR-0036)

----------------------

Phase 1

Platform

[x] CPUID and AVX Feature Detection
[ ] Huge Pages
[ ] NUMA

----------------------

Phase 2

Memory

[x] Arena
[x] Pool
[x] Alignment and Scratch Buffer

----------------------

Phase 3

Scheduler

[x] Thread Pool
[x] Queue (Reference Implementation)
[x] Lock-Free Queue
[x] Work Stealing
[x] Shared Task State (PR-0016)
[x] Task Handle / Future / Join (PR-0016)
[x] Scheduler Lifecycle Contract (PR-0017)
[x] Scheduler Correctness Hardening (PR-0017)
[x] Drain Shutdown Semantics (PR-0017)
[x] Global / Local Queue Role Validation (PR-0017)
[x] Lock-Free Queue Correctness Hardening (PR-0017)
[x] Direct Scheduler Concurrency Tests (PR-0017)
[x] Observable Work-Stealing Behavior Test (PR-0017)

----------------------

Phase 4

Big Integer

[x] GMP Wrapper

----------------------

Phase 5

Binary Splitting

[x] Node
[x] Merge
[x] Recursive Split
[x] Parallel API Refactoring
[x] Chudnovsky Leaf Integration (PR-0018)
[x] Input Range Validation (PR-0018)
[x] Small Known-Digits Integration Test (PR-0018)
[x] Parallel Cutoff Policy (PR-0019)
[x] Parallel Execution (PR-0019)
[x] Parallel Merge (PR-0019)

----------------------

Phase 6

Chudnovsky

[x] End-to-End Formula (PR-0020)
[x] Integer Fixed-Point Finalization (PR-0020)
[x] Precision and Guard-Digit Policy (PR-0020)
[x] Digit-to-Term Conversion (PR-0020)
[x] Normalized Decimal Output (PR-0020)
[x] Production Known-Digits Integration Test (PR-0020)
[x] End-to-End Benchmark (PR-0020)

----------------------

Phase 7

Storage

[x] PR-0025 Runtime Storage Foundation
[x] PR-0026 Synchronous Out-of-Core Stabilization
[x] PR-0027 Asynchronous Storage Pipeline
[x] PR-0028 Concurrent Storage Pipeline Implementation
[x] PR-0029 Measurement and Bottleneck Optimization
[x] PR-0040 Runtime Storage Run Isolation
[x] PR-0049 Segmented Runtime Chunk Storage beyond 1 GiB


----------------------

Phase 8

Checkpoint

[x] P/Q/T Block Format (PR-0021)
[x] Versioned Block Header and Payload Metadata (PR-0021)
[x] Atomic Temporary File Commit (PR-0021)
[x] Manifest Format (PR-0021)
[x] Structural Block Validation (PR-0022)
[x] Payload Checksum Validation (PR-0022)
[x] Independent Modular P/Q/T Verification (PR-0022)
[x] Manifest Consistency Validation (PR-0022)
[x] Resume from Verified Blocks Only (PR-0022)
[x] Corrupt Block Quarantine and Recalculation (PR-0022)
[x] Production Checkpoint Emission and Verified Resume (PR-0030)
[x] Live Checkpoint Telemetry and Automated CLI Resume Regression (PR-0031)
[x] Default Checkpoint Files and Resume-Only 0/0 Checkpoint Plan (PR-0032)
[x] PR-0041 Cross-Precision Checkpoint Promotion



----------------------

Phase 9

Progress

[x] Progress Phase Model (PR-0023)
[x] Thread-Safe Progress Tracker (PR-0023)
[x] Immutable Progress Snapshot (PR-0023)
[x] Terms, Blocks, and Merge-Level Counters (PR-0023)
[x] Speed, ETA, Memory, and Checkpoint Metrics (PR-0023)
[x] CLI Text Reporter (PR-0023)
[x] CLI JSON Reporter (PR-0023)
[x] TOML and CLI Progress Controls (PR-0023)
[x] Post-Override Configuration Validation (PR-0023)
[x] Resume Progress Reconstruction (PR-0023)
[x] Durable Checkpoint Gauge, Last-Committed Range, and JSON Schema v4 (PR-0031)
[x] Default Text Completion Evidence, Reporter Failure Propagation, and Compact TTY Record (PR-0032)
[x] End-to-End and Current-Phase ETA through Final Verification, JSON Schema v5 (PR-0037)
[x] Evidence-Driven Total and Phase ETA with Overdue Reporting, JSON Schema v6 (PR-0038)
[x] Configurable Text ETA Unit and Precision (PR-0039)

----------------------

Phase 10

Verification

[x] Canonical Final Output Inspection (PR-0024)
[x] Streaming SHA-256 and Manifest Hash Revalidation (PR-0024)
[x] Versioned Known Digits (PR-0024)
[x] Independent BBP Spot Check (PR-0024)
[x] GMP Decimal-to-Hex Cross-Check (PR-0024)
[x] Versioned Verification Manifest (PR-0024)
[x] CLI and Progress Integration (PR-0024)
[x] Bounded-Memory and Release Performance Validation (PR-0024)
[x] Divide-and-Conquer Decimal Import and Parallel BBP Samples (PR-0048)

----------------------

Phase 11

SIMD

----------------------

Phase 12

Assembly

----------------------

Phase 13

Benchmark

[x] Sequential and Parallel Chudnovsky Benchmark
[x] Storage Throughput and Concurrency Benchmarks
[x] Final Verification Benchmark
[x] Informational GitHub Actions Workflow (PR-0035)

----------------------

Phase 14

Performance Tuning
