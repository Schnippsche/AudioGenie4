// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

// Runs an operation "for every n": a fault at every call, a crash after every call (concept 6.7).  Test backend.

#include "testing/injecting_vfs.hpp"
#include "testing/simfs.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ag4 {

struct Outcome {
    bool threw = false;    // the operation ended with a Failure or another exception
    bool crashed = false;  // the operation was stopped by a simulated crash
    ag4_status status = AG4_OK;
    std::string message;
};

struct SweepReport {
    uint64_t calls = 0;  // the I/O calls of the fault-free run
    uint64_t cases = 0;  // the runs with a fault, or the checks after a crash
    std::vector<std::string> failures;
    bool ok() const { return failures.empty(); }
};

using Operation = std::function<void(Vfs&)>;

std::vector<FaultSpec> default_fault_specs();

// `check` returns "" if the file system is acceptable after the fault, otherwise what is wrong.  It is called once for the fault-free
// run (label "no fault") and once per fault.
using FaultCheck = std::function<std::string(const SimFs& after, const Outcome& outcome, const std::string& label)>;
SweepReport sweep_faults(const SimFs& initial, const Operation& op, const FaultCheck& check,
                         const std::vector<FaultSpec>& specs = default_fault_specs());

// The same on a REAL Vfs (the native backend on a real file system): a fault at every call of `op`, for every spec that fits the call.
// Crash faults are not run: a real file system cannot be stopped from inside the process (the crash proof for real file systems is
// dm-log-writes on a Linux runner, concept 6.7).  `reset` puts the test directory into its starting state before every run, `check` looks at
// the directory afterwards and returns "" if it is acceptable.  `check` is also called once for the fault-free run (label "no fault").
using RealReset = std::function<void()>;
using RealFaultCheck = std::function<std::string(const Outcome& outcome, const std::string& label)>;
SweepReport sweep_faults_real(Vfs& real, const RealReset& reset, const Operation& op, const RealFaultCheck& check,
                              const std::vector<FaultSpec>& specs = default_fault_specs());

// `check` gets the rebooted file system (a copy, it may repair it) and returns "" if it is acceptable.
using CrashCheck = std::function<std::string(SimFs& after_reboot, const std::string& label)>;
SweepReport sweep_crashes(const SimFs& initial, const Operation& op, const CrashCheck& check,
                          CrashCoverage coverage = CrashCoverage::Coarse);

}  // namespace ag4
