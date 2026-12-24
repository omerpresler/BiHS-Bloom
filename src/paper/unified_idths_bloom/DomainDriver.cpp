#include "../stp_bihs_bloom/rubik_sweeps_20261024/SweepRubik.h"
#include "RubiksInstances.h"
#include "UnifiedIDTHSBloom.h"
#include "TemplateAStar.h"
#include "MM.h"

#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

template <>
inline uint64_t unified_idths_bloom::BiHSBloomFilter<RubiksState>::stable_fingerprint(const RubiksState &s)
{
    return ::BiHSBloomFilter<RubiksState>::stable_fingerprint(s);
}

namespace {
using Clock = std::chrono::steady_clock;

class GlibcRandom {
public:
    explicit GlibcRandom(uint32_t seed) : values{seed} {
        for (int i = 1; i < 31; ++i) {
            int64_t value = 16807 * static_cast<int64_t>(static_cast<int32_t>(values.back())) % 2147483647;
            if (value < 0) value += 2147483647;
            values.push_back(static_cast<uint32_t>(value));
        }
        for (int i = 0; i < 3; ++i) values.push_back(values[i]);
        for (int i = 34; i < 344; ++i) values.push_back(values[i - 31] + values[i - 3]);
    }

    uint32_t Next() {
        const size_t i = values.size();
        values.push_back(values[i - 31] + values[i - 3]);
        return (values.back() >> 1) & 0x7fffffffU;
    }

private:
    std::vector<uint32_t> values;
};

RubiksState MakeStart(StrongRubik &environment, int instance, int walk, uint32_t seed) {
    RubiksState start;
    if (walk == -1) {
        if (instance < 0 || instance >= 10) throw std::invalid_argument("Invalid Korf instance");
        RubiksCubeInstances::GetKorfRubikInstance(start, instance);
    } else {
        if (walk < 0 || walk > 100) throw std::invalid_argument("Invalid scramble length");
        GlibcRandom random(seed);
        int lastFace = -1;
        for (int i = 0; i < walk; ++i) {
            RubiksAction move;
            do { move = random.Next() % 18; } while (move / 3 == lastFace);
            environment.ApplyAction(start, move);
            lastFace = move / 3;
        }
    }
    return start;
}

void PrintEndpoint(const RubiksState &start) {
    std::cout << "endpoint_state=";
    for (int p = 0; p < 12; ++p) {
        const int piece = start.edge.GetCubeInLoc(p);
        std::cout << (p ? ":" : "") << piece << '/' << start.edge.GetCubeOrientation(piece);
    }
    for (int p = 0; p < 8; ++p) {
        const int piece = start.corner.GetCubeInLoc(p);
        std::cout << ':' << piece << '/' << start.corner.GetCubeOrientation(piece);
    }
    std::cout << std::endl;
}

// The HOG2 rank for 45! cannot fit in uint64_t. The reference searches need
// unique keys within one search, so intern full permutations with equality.
class Pancake45Reference : public PancakePuzzle<45> {
    using State = PancakePuzzleState<45>;
    struct Fingerprint {
        size_t operator()(const State &s) const {
            return unified_idths_bloom::BiHSBloomFilter<State>::stable_fingerprint(s);
        }
    };
    mutable std::unordered_map<State, uint64_t, Fingerprint> ids;
public:
    explicit Pancake45Reference(int gap) : PancakePuzzle<45>(gap) {}
    uint64_t GetMaxHash() const override { return 0; }
    uint64_t GetStateHash(const State &s) const override {
        return ids.emplace(s, ids.size()).first->second;
    }
};

template<class State, class Env>
int Calibrate(Env &env, const State &start, const State &goal, const std::string &algorithm,
              const std::string &file) {
    std::vector<State> path;
    size_t count = 0;
    if (algorithm == "mm") {
        MM<State, PancakePuzzleAction, Env> search;
        search.GetPath(&env, start, goal, &env, &env, path);
        count = static_cast<size_t>(search.GetNumForwardItems()) + search.GetNumBackwardItems();
    } else if (algorithm == "astar" || algorithm == "rev_astar") {
        TemplateAStar<State, PancakePuzzleAction, Env> search;
        if (algorithm == "astar") search.GetPath(&env, start, goal, path);
        else search.GetPath(&env, goal, start, path);
        count = search.openClosedList.size();
    } else {
        throw std::invalid_argument("Unknown calibration reference");
    }
    if (algorithm == "rev_astar") std::reverse(path.begin(), path.end());
    if (!count || path.empty() || path.front() != start || path.back() != goal)
        throw std::runtime_error("Reference did not return a complete path");
    for (size_t i = 1; i < path.size(); ++i) {
        std::vector<State> neighbors;
        env.GetSuccessors(path[i - 1], neighbors);
        if (std::find(neighbors.begin(), neighbors.end(), path[i]) == neighbors.end())
            throw std::runtime_error("Invalid reference path");
    }
    std::ofstream out(file);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << "algorithm,status,solution_length,memory_items,state_bits\n"
        << algorithm << ",ok," << path.size() - 1 << ',' << count << ',' << get_state_size(start) << '\n';
    out.close();
    return 0;
}

template<class State, class Action, class Env>
int Search(Env &env, State start, State goal, char **args) {
    using namespace unified_idths_bloom;
    const size_t budget = std::stoull(args[0]);
    const int optimum = std::stoi(args[1]);
    const unsigned bloom = std::stoul(args[2]);
    const int f2f = std::stoi(args[3]);
    const uint64_t seed = std::stoull(args[4]);
    const std::string file = args[5];
    if ((bloom != 0 && bloom != 50) || (f2f != 0 && f2f != 1))
        throw std::invalid_argument("Invalid Bloom or F2F setting");
    const bool fixed = bloom && !f2f;
    UnifiedIDTHSBloom<State, Action, Env> search(env, budget, bloom,
        fixed ? SplitByFirstScan : SplitByWholeRound,
        fixed ? ExactMatching::FixedDepth : ExactMatching::LegacyIDTHS);
    search.EnableIncreasingK();
    search.EnableOccupancyRecovery();
    search.EnableConvergenceFallback();
    search.SetBloomSeed(seed);
    search.SetUseFrontToFrontBound(f2f != 0);
    search.SetUseConsistentErrorBound(true);
    const auto begin = Clock::now();
    const auto path = search.GetPath(start, goal);
    const double seconds = std::chrono::duration<double>(Clock::now() - begin).count();
    State reached = start;
    for (const auto move : path) env.ApplyAction(reached, move);
    if (reached != goal || (optimum >= 0 && path.size() != static_cast<size_t>(optimum)) ||
        search.GetPeakExactStoredStates() > search.GetExactStateCapacity())
        throw std::runtime_error("Invalid path, length, or exact capacity");

    const auto &scans = search.GetScanStats();
    std::ofstream out(file);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << "status,time,solution_length,state_bits,logical_budget_bytes,filter_bytes,exact_capacity,"
           "peak_exact_states,expanded,generated,bound_cycles,forward_bloom_scans,backward_bloom_scans,"
           "type_split_scans,materialization_scans,intersection_scans,split_policy,exact_matching\n";
    out << (optimum >= 0 ? "ok" : "path_verified") << ',' << std::setprecision(17) << seconds
        << ',' << path.size() << ',' << get_state_size(start) << ',' << budget << ','
        << search.GetBloomFilterBytes() << ',' << search.GetExactStateCapacity() << ','
        << search.GetPeakExactStoredStates() << ',' << search.GetTotalNodesExpanded() << ','
        << search.GetTotalNodesGenerated() << ',' << scans.boundCycles << ','
        << scans.forwardBloomScans << ',' << scans.backwardBloomScans << ',' << scans.typeSplitScans
        << ',' << scans.materializationScans << ',' << scans.intersectionScans << ','
        << (fixed ? "bloom,fixed" : "idths,idths") << '\n';
    out.close();
    if (bloom) {
        std::ofstream trace(file + ".convergence.csv");
        trace.exceptions(std::ios::failbit | std::ios::badbit);
        trace << "cycle,depth,iteration,insertions,bits_set,fill_ratio,k_hashes,"
                 "materialized_total,type_index,type_count\n";
        for (const auto &s : search.GetIterStats()) {
            trace << s.boundCycle << ',' << s.totalDepth << ',' << s.iteration << ',' << s.nInserted
                  << ',' << s.bitsSet << ',' << s.fillRatio << ',' << s.kHashes
                  << ',' << s.materializedTotalStates << ',' << s.typeIndex << ',' << s.typeCount << '\n';
        }
        trace.close();
    }
    return 0;
}

template<int N>
int Pancake(int instance, int gap, bool calibration, char **args) {
    PancakePuzzleState<N> start, goal;
    GlibcRandom random(2017218);
    for (int i = 0; i <= instance; ++i) {
        start = goal;
        for (int j = 0; j < N; ++j)
            std::swap(start.puzzle[j], start.puzzle[j + random.Next() % (N - j)]);
    }
    std::cout << "endpoint=";
    for (int j = 0; j < N; ++j) std::cout << (j ? ":" : "") << start.puzzle[j];
    std::cout << std::endl;
    if (calibration) {
        using Reference = typename std::conditional<N == 45, Pancake45Reference, PancakePuzzle<N>>::type;
        Reference env(gap);
        return Calibrate(env, start, goal, args[0], args[1]);
    }
    PancakePuzzle<N> env(gap);
    return Search<PancakePuzzleState<N>, PancakePuzzleAction>(env, start, goal, args);
}
}

int main(int argc, char **argv) try {
    if (argc < 2) throw std::invalid_argument("Missing domain");
    const std::string domain = argv[1];
    if (domain == "rubik" && argc == 12) {
        StrongRubik env(argv[2], "pdb-8c-6e-6e");
        const auto start = MakeStart(env, std::stoi(argv[3]), std::stoi(argv[4]), std::stoul(argv[5]));
        PrintEndpoint(start);
        return Search<RubiksState, RubiksAction>(env, start, RubiksState{}, argv + 6);
    }
    if (domain != "pancake" || (argc != 7 && argc != 11))
        throw std::invalid_argument("Expected pancake size instance gap reference output, or search arguments");
    const int size = std::stoi(argv[2]), instance = std::stoi(argv[3]), gap = std::stoi(argv[4]);
    if (instance < 0 || instance >= 100 || gap < 0 || gap > 3)
        throw std::invalid_argument("Invalid Pancake instance or heuristic");
    const bool calibration = argc == 7;
    switch (size) {
        case 12: return Pancake<12>(instance, gap, calibration, argv + 5);
        case 14: return Pancake<14>(instance, gap, calibration, argv + 5);
        case 16: return Pancake<16>(instance, gap, calibration, argv + 5);
        case 20: return Pancake<20>(instance, gap, calibration, argv + 5);
        case 45: return Pancake<45>(instance, gap, calibration, argv + 5);
        default: throw std::invalid_argument("Unsupported Pancake size");
    }
} catch (const std::bad_alloc &) {
    std::cerr << "Out of memory\n";
    return 3;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 2;
}
