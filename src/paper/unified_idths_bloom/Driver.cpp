#include "STPInstances.h"
#include "UnifiedIDTHSBloom.h"

#include <chrono>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>

namespace {

using State = MNPuzzleState<4, 4>;
using Environment = MNPuzzle<4, 4>;
using Search = unified_idths_bloom::UnifiedIDTHSBloom<State, slideDir, Environment>;

constexpr char kUsage[] =
    "Usage: unified_idths_bloom --instance N --params-input FILE --budget-percent 50|10|1 "
    "--bloom-budget-percent 0..50 --split-policy bloom|idths --f2f 0|1 "
    "--summary-output FILE [--bounds-output FILE] [--bloom-seed N] "
    "[--exact-matching fixed|idths] [--budget-rounding shared-kib|legacy-idths]\n";

uint64_t ParseUnsigned(const std::string &value, const std::string &field)
{
    if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos)
        throw std::invalid_argument("Invalid integer for " + field + ": " + value);
    return std::stoull(value);
}

struct Calibration {
    uint64_t bestUM = 0;
    uint64_t optimalLength = 0;
};

Calibration LoadCalibration(const std::string &file, uint64_t instance)
{
    std::ifstream input(file);
    std::string line;
    if (!std::getline(input, line) ||
        line.find("domain,instance,status,solution_length,min_memory_items,") != 0)
        throw std::runtime_error("Expected the calibrated STP params.csv schema");

    Calibration result;
    while (std::getline(input, line)) {
        if (line.empty()) continue;
        std::istringstream row(line);
        std::string domain, id, status, length, bestUM;
        std::getline(row, domain, ',');
        std::getline(row, id, ',');
        if (domain != "stp" || ParseUnsigned(id, "calibration instance") != instance) continue;
        if (result.bestUM)
            throw std::runtime_error("Duplicate matching calibration");
        std::getline(row, status, ',');
        if (status != "ok")
            throw std::runtime_error("The matching STP calibration did not succeed");
        std::getline(row, length, ',');
        std::getline(row, bestUM, ',');
        result = {ParseUnsigned(bestUM, "best UM"), ParseUnsigned(length, "optimal length")};
        if (!result.bestUM)
            throw std::runtime_error("The matching STP calibration has no best UM");
    }
    if (!result.bestUM)
        throw std::runtime_error("Missing matching STP calibration");
    return result;
}

std::string CsvString(const std::string &value)
{
    std::string escaped = "\"";
    for (char character : value) {
        if (character == '"') escaped += '"';
        escaped += character;
    }
    return escaped + '"';
}

void WriteBounds(const std::string &file, const Search &search)
{
    std::ofstream output(file);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << "cycle,total_bound,forward_depth,backward_depth,forward_expanded,backward_expanded,"
              "first_forward_expanded,first_backward_expanded,next_bound,cumulative_expanded\n";
    for (const auto &row : search.GetBoundStats()) {
        output << row.cycle << ',' << row.totalBound << ',' << row.forwardDepth << ','
               << row.backwardDepth << ',' << row.forwardWork << ',' << row.backwardWork << ','
               << row.firstForwardWork << ',' << row.firstBackwardWork << ',' << row.nextBound
               << ',' << row.cumulativeNodesExpanded << '\n';
    }
    output.close();
}

} // namespace

int main(int argc, char **argv)
{
    if (argc == 2 && std::string(argv[1]) == "--help") {
        std::cout << kUsage;
        return 0;
    }
    try {
        std::map<std::string, std::string> options{
            {"--instance", ""}, {"--params-input", ""}, {"--budget-percent", ""},
            {"--bloom-budget-percent", ""}, {"--split-policy", ""}, {"--f2f", ""},
            {"--summary-output", ""}, {"--bounds-output", ""}, {"--bloom-seed", ""},
            {"--exact-matching", ""}, {"--budget-rounding", ""}
        };
        for (int index = 1; index < argc; index += 2) {
            const auto entry = options.find(argv[index]);
            if (entry == options.end() || !entry->second.empty() || index + 1 == argc || !argv[index + 1][0])
                throw std::invalid_argument("Unknown, duplicate, or incomplete option: " + std::string(argv[index]));
            entry->second = argv[index + 1];
        }

        const auto instance = ParseUnsigned(options.at("--instance"), "--instance");
        const auto budgetPercent = ParseUnsigned(options.at("--budget-percent"), "--budget-percent");
        const auto bloomPercent = ParseUnsigned(options.at("--bloom-budget-percent"), "--bloom-budget-percent");
        const auto f2f = ParseUnsigned(options.at("--f2f"), "--f2f");
        const auto &policy = options.at("--split-policy");
        const auto &params = options.at("--params-input");
        const auto &summary = options.at("--summary-output");
        const auto &bounds = options.at("--bounds-output");
        auto matching = options.at("--exact-matching");
        if (matching.empty()) matching = bloomPercent == 0 && policy == "idths" ? "idths" : "fixed";
        auto rounding = options.at("--budget-rounding");
        if (rounding.empty()) rounding = bloomPercent == 0 && matching == "idths" ? "legacy-idths" : "shared-kib";
        if (instance >= 100 || (budgetPercent != 50 && budgetPercent != 10 && budgetPercent != 1) ||
            bloomPercent > 50 || f2f > 1 || (policy != "bloom" && policy != "idths") ||
            (matching != "fixed" && matching != "idths") ||
            (rounding != "shared-kib" && rounding != "legacy-idths") ||
            params.empty() || summary.empty() || summary == params ||
            (!bounds.empty() && (bounds == summary || bounds == params)))
            throw std::invalid_argument("Invalid STP configuration");

        const auto calibration = LoadCalibration(params, instance);
        const size_t stateBits = get_state_size(State{});
        const uint64_t numeratorPerState = stateBits * budgetPercent;
        if (calibration.bestUM > (std::numeric_limits<uint64_t>::max() - 409600) / numeratorPerState)
            throw std::overflow_error("Calibrated budget overflows");
        const uint64_t budgetNumerator = calibration.bestUM * numeratorPerState;
        const uint64_t budgetKiB = std::max<uint64_t>(1, (budgetNumerator + 409600) / 819200);
        // The archived IDTHS driver scanned after inserting one more
        // state than its nominal capacity. Count that state in the budget.
        const uint64_t historicalCapacity = std::max<uint64_t>(2, calibration.bestUM * budgetPercent / 100) + 1;
        const uint64_t budgetBytes = rounding == "legacy-idths" ? (historicalCapacity * stateBits + 7) / 8
                                                               : budgetKiB * 1024;
        if (budgetBytes > std::numeric_limits<size_t>::max())
            throw std::overflow_error("Calibrated budget exceeds size_t");

        using namespace unified_idths_bloom;
        const auto split = policy == "bloom" ? SplitByFirstScan : SplitByWholeRound;
        Environment env;
        State start = STP::GetKorfInstance(static_cast<int>(instance));
        State goal;
        goal.Reset();
        Search search(env, static_cast<size_t>(budgetBytes), static_cast<unsigned>(bloomPercent), split,
                      matching == "idths" ? ExactMatching::LegacyIDTHS : ExactMatching::FixedDepth);
        search.EnableIncreasingK();
        search.EnableOccupancyRecovery();
        search.SetUseConsistentErrorBound(true);
        search.SetUseFrontToFrontBound(f2f != 0);
        const auto &bloomSeed = options.at("--bloom-seed");
        if (!bloomSeed.empty())
            search.SetBloomSeed(ParseUnsigned(bloomSeed, "--bloom-seed"));

        std::string status = "ok";
        std::vector<slideDir> path;
        double seconds = 0;
        const auto begin = std::chrono::steady_clock::now();
        try {
            path = search.GetPath(start, goal);
            seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        } catch (const std::bad_alloc &) {
            status = "oom";
            seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        }
        if (status == "ok") {
            State reached = start;
            for (const auto action : path) env.ApplyAction(reached, action);
            if (reached != goal || path.size() != calibration.optimalLength ||
                search.GetPeakExactStoredStates() > search.GetExactStateCapacity())
                status = "invalid_result";
        }

        const auto &scans = search.GetScanStats();
        std::ofstream output(summary);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output << "domain,heuristic,instance,budget_percent,bloom_budget_percent,split_policy,f2f,calibration,"
                  "best_um_states,state_bits,target_bytes,logical_budget_bytes,filter_bytes,min_items,"
                  "exact_capacity,peak_exact_states,bloom_seed,status,time,solution_length,expanded,generated,"
                  "bound_cycles,forward_bloom_scans,backward_bloom_scans,type_split_scans,"
                  "materialization_scans,intersection_scans,exact_matching,budget_rounding,"
                  "table_full_backward_scans,end_cycle_backward_scans,only_forward_empty_cycles\n";
        output << "stp,manhattan," << instance << ',' << budgetPercent << ',' << bloomPercent << ','
               << policy << ',' << f2f << ',' << CsvString(params) << ',' << calibration.bestUM << ','
               << stateBits << ',' << budgetNumerator / 800 << ',' << search.GetMemoryBudgetBytes() << ','
               << search.GetBloomFilterBytes() << ',' << search.GetMinItems() << ',' << search.GetExactStateCapacity() << ','
               << search.GetPeakExactStoredStates() << ',' << bloomSeed << ',' << status << ','
               << std::setprecision(std::numeric_limits<double>::max_digits10) << seconds << ','
               << (status == "ok" ? static_cast<int>(path.size()) : -1) << ','
               << search.GetTotalNodesExpanded() << ',' << search.GetTotalNodesGenerated() << ','
               << scans.boundCycles << ',' << scans.forwardBloomScans << ',' << scans.backwardBloomScans << ','
               << scans.typeSplitScans << ',' << scans.materializationScans << ',' << scans.intersectionScans << ','
               << matching << ',' << rounding << ',' << scans.tableFullBackwardScans << ','
               << scans.endCycleBackwardScans << ',' << scans.onlyForwardEmptyCycles << '\n';
        output.close();
        if (!bounds.empty()) WriteBounds(bounds, search);
        return status == "ok" ? 0 : 2;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n' << kUsage;
        return 2;
    }
}
