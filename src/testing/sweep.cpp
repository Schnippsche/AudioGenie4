// SPDX-License-Identifier: LGPL-2.1-or-later
#include "testing/sweep.hpp"

#include "abi/guard.hpp"

#include <exception>

namespace ag4 {
namespace {

Outcome run(const Operation& op, Vfs& vfs) {
    Outcome outcome;
    try {
        op(vfs);
    } catch (const SimulatedCrash&) {
        outcome.crashed = true;
    } catch (const Failure& f) {
        outcome.threw = true;
        outcome.status = f.status();
        outcome.message = f.what();
    } catch (const std::exception& e) {
        outcome.threw = true;
        outcome.status = AG4_INTERNAL;
        outcome.message = e.what();
    }
    return outcome;
}

// The fault-free run: the final state, the number of calls and their kinds.
struct DryRun {
    explicit DryRun(const SimFs& initial) : after(initial) {}
    SimFs after;
    std::vector<Op> log;
    Outcome outcome;
    uint64_t calls = 0;
    bool failed() const { return outcome.threw || outcome.crashed; }
};

DryRun dry_run(const SimFs& initial, const Operation& op) {
    DryRun dry(initial);
    InjectingVfs vfs(dry.after);
    dry.outcome = run(op, vfs);
    dry.calls = vfs.calls();
    dry.log = vfs.log();
    return dry;
}

}  // namespace

std::vector<FaultSpec> default_fault_specs() {
    return {{FaultKind::Error, AG4_IO_ERROR},
            {FaultKind::Error, AG4_DISK_FULL},
            {FaultKind::ShortWrite, AG4_DISK_FULL},
            {FaultKind::ShortRead, AG4_IO_ERROR},
            {FaultKind::ReplaceIncomplete, AG4_REPLACE_INCOMPLETE}};
}

SweepReport sweep_faults(const SimFs& initial, const Operation& op, const FaultCheck& check, const std::vector<FaultSpec>& specs) {
    SweepReport report;
    const DryRun dry = dry_run(initial, op);
    report.calls = dry.calls;
    if (dry.failed()) {
        report.failures.push_back("the operation fails without any fault: " + dry.outcome.message);
        return report;
    }
    if (const std::string problem = check(dry.after, dry.outcome, "no fault"); !problem.empty())
        report.failures.push_back("no fault: " + problem);

    for (uint64_t n = 1; n <= report.calls; ++n) {
        const Op call = dry.log[static_cast<size_t>(n - 1)];
        for (const FaultSpec& spec : specs) {
            if (spec.kind == FaultKind::Crash || !applicable(spec.kind, call)) continue;
            const std::string label = std::string(fault_name(spec.kind)) + " (" + ag4_status_name(spec.status) + ") at call " +
                                      std::to_string(n) + " (" + op_name(call) + ")";
            SimFs fs = initial;
            InjectingVfs vfs(fs, Plan{n, spec.kind, spec.status});
            const Outcome result = run(op, vfs);
            ++report.cases;
            if (const std::string problem = check(fs, result, label); !problem.empty()) report.failures.push_back(label + ": " + problem);
        }
    }
    return report;
}

SweepReport sweep_faults_real(Vfs& real, const RealReset& reset, const Operation& op, const RealFaultCheck& check,
                              const std::vector<FaultSpec>& specs) {
    SweepReport report;
    // The fault-free run: counts the calls, and its result must be acceptable.
    reset();
    InjectingVfs counting(real);
    const Outcome dry = run(op, counting);
    report.calls = counting.calls();
    const std::vector<Op> log = counting.log();
    if (dry.threw || dry.crashed) {
        report.failures.push_back("the operation fails without any fault: " + dry.message);
        return report;
    }
    if (const std::string problem = check(dry, "no fault"); !problem.empty()) report.failures.push_back("no fault: " + problem);

    for (uint64_t n = 1; n <= report.calls; ++n) {
        const Op call = log[static_cast<size_t>(n - 1)];
        for (const FaultSpec& spec : specs) {
            if (spec.kind == FaultKind::Crash || !applicable(spec.kind, call)) continue;
            const std::string label = std::string(fault_name(spec.kind)) + " (" + ag4_status_name(spec.status) + ") at call " +
                                      std::to_string(n) + " (" + op_name(call) + ")";
            reset();
            InjectingVfs vfs(real, Plan{n, spec.kind, spec.status});
            const Outcome result = run(op, vfs);
            ++report.cases;
            if (const std::string problem = check(result, label); !problem.empty()) report.failures.push_back(label + ": " + problem);
        }
    }
    return report;
}

SweepReport sweep_crashes(const SimFs& initial, const Operation& op, const CrashCheck& check, CrashCoverage coverage) {
    SweepReport report;
    const DryRun dry = dry_run(initial, op);
    report.calls = dry.calls;
    if (dry.failed()) {
        report.failures.push_back("the operation fails without any fault: " + dry.outcome.message);
        return report;
    }

    for (uint64_t n = 1; n <= report.calls; ++n) {
        SimFs fs = initial;
        InjectingVfs vfs(fs, Plan{n + 1, FaultKind::Crash});  // the crash comes before call n + 1, i.e. after call n
        (void)run(op, vfs);
        for (const CrashVariant& variant : fs.crash_variants(coverage)) {
            SimFs rebooted = fs;
            rebooted.crash(variant);
            const std::string label = "crash after call " + std::to_string(n) + " (" + op_name(dry.log[static_cast<size_t>(n - 1)]) +
                                      "), " + variant.describe();
            ++report.cases;
            if (const std::string problem = check(rebooted, label); !problem.empty()) report.failures.push_back(label + ": " + problem);
        }
    }
    return report;
}

}  // namespace ag4
