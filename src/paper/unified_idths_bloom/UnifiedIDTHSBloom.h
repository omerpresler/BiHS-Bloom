#pragma once

// Derived from the frozen STP comparison search in the 2026-12-02 report.
#include <type_traits>
#include <algorithm>
#include <iostream>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>
#include <array>
#include <unordered_map>
#include <fstream>
#include <memory>
#include <limits>
#include <set>

#include "BloomFilter.h"
#include "../stp_bihs_bloom/BloomUtil.h"

namespace unified_idths_bloom {

namespace BiHSBloomHelper {
    template <typename State, typename Action>
    struct StateFingerprint {
        static constexpr bool incremental = false;

        static uint64_t hash(const State& state)
        {
            return BiHSBloomFilter<State>::stable_fingerprint(state);
        }

        static uint64_t apply(uint64_t, const State& state, Action)
        {
            return hash(state);
        }
    };

    template <int W, int H>
    struct StateFingerprint<MNPuzzleState<W, H>, slideDir> {
        static constexpr bool incremental = true;

        static uint64_t zobrist(unsigned pos, unsigned tile)
        {
            return BiHSBloomFilter<MNPuzzleState<W, H>>::template zobrist_value<W * H>(pos, tile);
        }

        static uint64_t hash(const MNPuzzleState<W, H>& state)
        {
            return BiHSBloomFilter<MNPuzzleState<W, H>>::stable_fingerprint(state);
        }

        static uint64_t apply(uint64_t h, const MNPuzzleState<W, H>& state, slideDir action)
        {
            unsigned blank = state.blank;
            unsigned tile_pos = blank;
            switch (action) {
                case kUp: tile_pos = blank - W; break;
                case kDown: tile_pos = blank + W; break;
                case kLeft: tile_pos = blank - 1; break;
                case kRight: tile_pos = blank + 1; break;
                case kNoSlide: return h;
            }

            unsigned tile = (unsigned)state.puzzle[tile_pos];
            h ^= zobrist(blank, 0);
            h ^= zobrist(tile_pos, tile);
            h ^= zobrist(blank, tile);
            h ^= zobrist(tile_pos, 0);
            return h;
        }
    };

    template <int N>
    struct StateFingerprint<PancakePuzzleState<N>, PancakePuzzleAction> {
        static constexpr bool incremental = true;

        static uint64_t zobrist(unsigned pos, unsigned tile)
        {
            return BiHSBloomFilter<PancakePuzzleState<N>>::template zobrist_value<N>(pos, tile);
        }

        static uint64_t hash(const PancakePuzzleState<N>& state)
        {
            return BiHSBloomFilter<PancakePuzzleState<N>>::stable_fingerprint(state);
        }

        static uint64_t apply(uint64_t h, const PancakePuzzleState<N>& state, PancakePuzzleAction action)
        {
            if (action <= 1) {
                return h;
            }

            unsigned upper = 0;
            unsigned lower = std::min<unsigned>(action - 1, N - 1);
            while (upper < lower) {
                unsigned upperTile = static_cast<unsigned>(state.puzzle[upper]);
                unsigned lowerTile = static_cast<unsigned>(state.puzzle[lower]);
                h ^= zobrist(upper, upperTile);
                h ^= zobrist(lower, lowerTile);
                h ^= zobrist(upper, lowerTile);
                h ^= zobrist(lower, upperTile);
                ++upper;
                --lower;
            }
            return h;
        }
    };

    template <>
    struct StateFingerprint<RCState, RCAction> {
        static constexpr bool incremental = false;

        static uint64_t hash(const RCState& state)
        {
            return BiHSBloomFilter<RCState>::stable_fingerprint(state);
        }

        static uint64_t apply(uint64_t, const RCState& state, RCAction)
        {
            return hash(state);
        }
    };

    template <typename Env, typename State, typename Action>
    auto get_actions(Env& env, const State& curr, std::vector<Action>& actions, Action last_action, int)
        -> decltype(env.GetActions(curr, actions, last_action), void())
    {
        env.GetActions(curr, actions, last_action);
    }

    template <typename Env, typename State, typename Action>
    void get_actions(Env& env, const State& curr, std::vector<Action>& actions, Action last_action, double)
    {
        env.GetActions(curr, actions);
        Action inv = last_action;
        env.InvertAction(inv);
        for(auto it = actions.begin(); it != actions.end(); ++it) {
            if (*it == inv) {
                actions.erase(it);
                break;
            }
        }
    }

    template <typename Env, typename State>
    auto store_goal(Env& env, State& goal, int)
        -> decltype(env.StoreGoal(goal), void())
    {
        env.StoreGoal(goal);
    }

    template <typename Env, typename State>
    void store_goal(Env&, State&, double)
    {
    }

    template <typename Env>
    auto clear_goal(Env &env, int) -> decltype(env.ClearGoal(), void())
    {
        env.ClearGoal();
    }

    template <typename Env>
    void clear_goal(Env&, double)
    {
    }
}

struct SplitInput {
    int nextBound;
    int currentBound;
    int forwardDepth;
    uint64_t firstForwardWork;
    uint64_t firstBackwardWork;
    uint64_t roundForwardWork;
    uint64_t roundBackwardWork;
};

using SplitFunction = int (*)(const SplitInput &);

enum class ExactMatching { FixedDepth, LegacyIDTHS };

inline int SplitByFirstScan(const SplitInput &input)
{
    if (input.currentBound < 0)
        return input.nextBound / 2;
    if (input.firstForwardWork == 0 || input.firstBackwardWork == 0)
        return (input.nextBound + 1) / 2;
    return input.forwardDepth + (input.firstForwardWork <= input.firstBackwardWork
                                 ? input.nextBound - input.currentBound : 0);
}

inline int SplitByWholeRound(const SplitInput &input)
{
    if (input.currentBound < 0)
        return input.nextBound / 2;
    return input.forwardDepth + (input.roundForwardWork <= input.roundBackwardWork
                                 ? input.nextBound - input.currentBound : 0);
}

template <class state, class action, class environment>
class UnifiedIDTHSBloom {
public:
    UnifiedIDTHSBloom(const environment &searchEnvironment, size_t budgetBytes,
                     unsigned bloomPercent, SplitFunction split,
                     ExactMatching matching = ExactMatching::FixedDepth)
        : splitDepth(split), legacyMatching(matching == ExactMatching::LegacyIDTHS),
          env(searchEnvironment)
    {
        if (!splitDepth)
            throw std::invalid_argument("A depth split function is required");
        const size_t stateBits = get_state_size(state{});
        if (bloomPercent > 50 || budgetBytes > std::numeric_limits<size_t>::max() / 8 || stateBits == 0)
            throw std::invalid_argument("Invalid logical budget or Bloom percentage");
        memoryBudgetBytes = budgetBytes;
        bloomFilterBytes = (budgetBytes / 100) * bloomPercent
                         + (budgetBytes % 100) * bloomPercent / 100;
        exactStateCapacity = (budgetBytes - bloomFilterBytes) * 8 / stateBits;
        if (!exactStateCapacity || (bloomPercent && !bloomFilterBytes))
            throw std::invalid_argument("Budget too small for the selected storage split");
        min_items = bloomFilterBytes ? budgetBytes * 8 / stateBits : 0;
    }

    struct IterationStat {
        int    totalDepth;
        int    iteration;
        size_t nInserted;
        size_t nUnique;
        double estimatedFP;
        size_t bitsSet;
        size_t kHashes;
        double fillRatio;
        double expectedFillRatio;
        size_t materializedForwardStates;
        size_t materializedBackwardStates;
        size_t materializedTotalStates;
        bool   isTypeSplit;
        size_t typeIndex;
        size_t typeCount;
        uint64_t boundCycle;
        int forwardDepth;
        int backwardDepth;
        uint64_t cumulativeForwardBloomScans;
        uint64_t cumulativeBackwardBloomScans;
        uint64_t cumulativeTypeSplitScans;
        uint64_t firstForwardWork;
        uint64_t firstBackwardWork;
        int observedNextF;
        bool isForwardScan;
        uint64_t nodesExpandedThisScan;
        uint64_t cumulativeNodesExpanded;
    };

    struct ScanStats {
        uint64_t boundCycles = 0;
        uint64_t forwardBloomScans = 0;
        uint64_t backwardBloomScans = 0;
        uint64_t typeSplitScans = 0;
        uint64_t materializationScans = 0;
        uint64_t intersectionScans = 0;
        uint64_t tableFullBackwardScans = 0;
        uint64_t endCycleBackwardScans = 0;
        uint64_t onlyForwardEmptyCycles = 0;

        uint64_t FrontierScans() const { return forwardBloomScans + backwardBloomScans; }
        uint64_t ExtractionScans() const { return materializationScans + intersectionScans; }
        uint64_t TotalScans() const { return FrontierScans() + ExtractionScans(); }
    };

    struct BoundStat {
        uint64_t cycle;
        int totalBound;
        int forwardDepth;
        int backwardDepth;
        uint64_t forwardWork;
        uint64_t backwardWork;
        uint64_t firstForwardWork;
        uint64_t firstBackwardWork;
        int nextBound;
        uint64_t cumulativeNodesExpanded;
    };

    enum class LevelPhase {
        FRONTIER,
        MATERIALIZATION,
        INTERSECTION
    };

    // One row is one concrete scan at one unit-cost depth. Counterfactual
    // consistency counts are local tests on nodes retained by the active run;
    // they are not an estimate of the complete alternative search tree.
    struct LevelStat {
        uint64_t boundCycle = 0;
        uint64_t scanOrdinal = 0;
        LevelPhase phase = LevelPhase::FRONTIER;
        bool isForward = true;
        int totalBound = 0;
        int targetDepth = 0;
        int depth = 0;
        uint64_t visits = 0;
        uint64_t expanded = 0;
        uint64_t generated = 0;
        uint64_t accepted = 0;
        uint64_t basePruned = 0;
        uint64_t consistencyChecks = 0;
        uint64_t actualConsistencyPruned = 0;
        uint64_t shadowConsistencyWouldPrune = 0;
        uint64_t bloomChecks = 0;
        uint64_t bloomRejected = 0;
        uint64_t frontierInserted = 0;
    };

    uint64_t GetTotalNodesExpanded() const { return totalNodesExpanded; }
    const std::vector<IterationStat>& GetIterStats() const { return iterStats; }
    const ScanStats& GetScanStats() const { return scanStats; }
    const std::vector<BoundStat>& GetBoundStats() const { return boundStats; }
    const std::vector<LevelStat>& GetLevelStats() const { return levelStats; }
    uint64_t GetTotalNodesGenerated() const { return totalNodesGenerated; }
    // Final threshold only. Refinement passes reuse a bucket. When splitting
    // replaces the initial whole-frontier probe, count visited child types,
    // not that probe as an additional partition. Unvisited types do not count.
    void SetBloomSeed(uint64_t seed) {
        fixedBloomSeedEnabled = true;
        bloomSeedBase = seed;
    }
    bool HasFixedBloomSeed() const { return fixedBloomSeedEnabled; }
    uint64_t GetBloomSeed() const { return bloomSeedBase; }
    void SetUseConsistentErrorBound(bool enabled) {
        useConsistentErrorBound = enabled;
    }
    bool UsesConsistentErrorBound() const { return useConsistentErrorBound; }
    void SetUseFrontToFrontBound(bool enabled) { useFrontToFrontBound = enabled; }
    void EnableIncreasingK() { increasingKEnabled = true; }
    void EnableOccupancyRecovery() { occupancyRecoveryEnabled = true; }
    void EnableConvergenceFallback() { convergenceFallback = true; }

    size_t GetMemoryBudgetBytes() const { return memoryBudgetBytes; }
    size_t GetBloomFilterBytes() const { return bloomFilterBytes; }
    size_t GetMinItems() const { return min_items; }
    size_t GetExactStateCapacity() const { return exactStateCapacity; }

    void InitBloom(BiHSBloomFilter<state> *&bf, const BiHSBloomFilter<state> *predecessor = nullptr) {
        // Refinement reads the old filter while writing its replacement.
        if (bloomFilterBytes == 0)
            throw std::logic_error("Cannot allocate a filter in exact-only mode");
        const size_t m_bits = bloomFilterBytes * 8;
        size_t hashes = 1;
        if (increasingKEnabled)
            hashes = predecessor ? std::min<size_t>(16, predecessor->get_k() + 1) : 1;
        if (fixedBloomSeedEnabled) {
            const uint64_t filterSeed = bloomSeedBase +
                0x9E3779B97F4A7C15ULL * bloomFilterOrdinal++;
            bf = new BiHSBloomFilter<state>(m_bits, hashes, filterSeed);
        } else {
            bf = new BiHSBloomFilter<state>(m_bits, hashes);
        }
    }

    void SanityCheck(state &start, state &goal, std::vector<action> &path) {
        for (auto a : path) {
            env.ApplyAction(start, a);
        }
        if (start != goal) {
            throw std::runtime_error("Path is not valid");
        }
    }

    using StateWithPath = std::pair<state, std::vector<action>>;
    size_t GetPeakExactStoredStates() const { return peakExactStoredStates; }

    // Fingerprints select a small candidate bucket; full state equality decides
    // identity.  Keep every distinct state that shares a fingerprint so an
    // ordinary hash collision cannot create either a false intersection or a
    // false negative.
    class ExactStateTable {
    public:
        explicit ExactStateTable(size_t *peak = nullptr) : peak(peak) {}
        void reserve(size_t count) { entries.reserve(count); }
		size_t size() const { return entries.size(); }
		bool empty() const { return entries.empty(); }
        void Clear() { entries.clear(); }

        bool InsertIfAbsent(uint64_t fingerprint, const state &value,
                            const std::vector<action> &path) {
            auto range = entries.equal_range(fingerprint);
            for (auto it = range.first; it != range.second; ++it) {
                if (it->second.first == value) return false;
            }
            entries.emplace(fingerprint, StateWithPath{value, path});
            if (peak) *peak = std::max(*peak, entries.size());
            return true;
        }

        const StateWithPath *Find(uint64_t fingerprint, const state &value) const {
            auto range = entries.equal_range(fingerprint);
            for (auto it = range.first; it != range.second; ++it) {
                if (it->second.first == value) return &it->second;
            }
            return nullptr;
        }

        std::vector<const StateWithPath *> CandidatePointers() const {
            std::vector<const StateWithPath *> candidates;
            candidates.reserve(entries.size());
            for (const auto &entry : entries) candidates.push_back(&entry.second);
            return candidates;
        }

    private:
        size_t *peak;
        std::unordered_multimap<uint64_t, StateWithPath> entries;
    };

    struct PathExtractionResult {
        std::vector<action> path;
        size_t forwardStates;
        size_t backwardStates;
    };

    struct LegacyCandidate {
        StateWithPath stored;
        double heuristic;
        double error;
    };

    struct FrontierEstimate {
        size_t insertions = 0;
        double distinct = std::numeric_limits<double>::infinity();
    };

    enum class RecoverySide { None, Forward, Backward };

    FrontierEstimate EstimateFrontier(const BiHSBloomFilter<state> &filter) const {
        return {filter.get_n_inserted(), occupancyRecoveryEnabled
                    ? filter.estimate_distinct_items() : std::numeric_limits<double>::infinity()};
    }

    RecoverySide SelectRecoverySide(const FrontierEstimate &forward, const FrontierEstimate &backward) const {
        if (forward.insertions == 0 || backward.insertions == 0) return RecoverySide::None;
        if (std::min(forward.insertions, backward.insertions) <= min_items)
            return forward.insertions <= backward.insertions ? RecoverySide::Forward : RecoverySide::Backward;

        // Keep the original count trigger. The occupancy margin uses the
        // exact capacity alongside the live filter, in units of states.
        if (occupancyRecoveryEnabled &&
            std::min(forward.distinct, backward.distinct) <= 0.80 * GetExactStateCapacity())
            return forward.distinct <= backward.distinct ? RecoverySide::Forward : RecoverySide::Backward;
        return RecoverySide::None;
    }

    bool HashMatchesType(uint64_t hash, size_t typeIndex, size_t typeCount) const {
        return typeCount <= 1 || (hash % typeCount) == typeIndex;
    }

    // Match the conventional search definition used by the baselines: a node
    // is expanded exactly once when its successors are generated.  Keep the
    // per-scan counter for workload splitting and the run-wide counter for
    // reporting in sync at the expansion site.
    void BeginLevelScan(LevelPhase phase, bool isForward, int targetDepth,
                        int totalBound, uint64_t scanOrdinal) {
        activeLevelPhase = phase;
        activeLevelForward = isForward;
        activeLevelTargetDepth = targetDepth;
        activeLevelTotalBound = totalBound;
        activeLevelScanOrdinal = scanOrdinal;
        activeLevelContext = true;
        activeLevelIndices.clear();
    }

    LevelStat &GetLevelStat(int depth) {
        if (depth < 0) {
            throw std::runtime_error("BiHS-Bloom instrumentation received a negative depth");
        }
        const size_t missing = std::numeric_limits<size_t>::max();
        if (activeLevelIndices.size() <= static_cast<size_t>(depth))
            activeLevelIndices.resize(static_cast<size_t>(depth) + 1, missing);
        if (activeLevelIndices[depth] != missing)
            return levelStats[activeLevelIndices[depth]];

        levelStats.push_back(LevelStat{});
        activeLevelIndices[depth] = levelStats.size() - 1;
        LevelStat &result = levelStats.back();
        result.boundCycle = scanStats.boundCycles;
        result.scanOrdinal = activeLevelScanOrdinal;
        result.phase = activeLevelPhase;
        result.isForward = activeLevelForward;
        result.totalBound = activeLevelTotalBound;
        result.targetDepth = activeLevelTargetDepth;
        result.depth = depth;
        return result;
    }

    void RecordVisit(int depth) {
        if (activeLevelContext) GetLevelStat(depth).visits++;
    }

    void RecordNodeExpansion(int depth, size_t generated) {
        this->nodeExpanded++;
        this->totalNodesExpanded++;
        this->totalNodesGenerated += generated;
        if (activeLevelContext) {
            LevelStat &level = GetLevelStat(depth);
            level.expanded++;
            level.generated += generated;
        }
    }

    void RecordAccepted(int depth) {
        if (activeLevelContext) GetLevelStat(depth).accepted++;
    }

    void LoadActions(const state &curr, std::vector<action> &actions, int depth,
                     bool hasLast, action last, bool countReverseMove) {
        if (hasLast && !countReverseMove)
            BiHSBloomHelper::get_actions(env, curr, actions, last, 0);
        else
            env.GetActions(curr, actions);
        RecordNodeExpansion(depth, actions.size());
        if (hasLast && countReverseMove) {
            env.InvertAction(last);
            actions.erase(std::remove(actions.begin(), actions.end(), last), actions.end());
        }
    }

    void AddFrontierState(BiHSBloomFilter<state> *bf, uint64_t hash,
                          const state &frontierState, const state &origin,
                          double g, environment *originHeuristicEnv = nullptr) {
        if (originHeuristicEnv) {
            // The main environment has the opposite search endpoint stored as
            // its goal. Some environments (notably MNPuzzle) therefore ignore
            // HCost's second argument. Use a separate environment whose stored
            // goal is the frontier's own origin when computing g-h(x, origin).
            if (g == 0 && frontierState == origin) {
                bf->add_hash(hash, 0.0);
            } else {
                if (!originHeuristicEnv) {
                    throw std::runtime_error(
                        "Consistent-error frontier insertion requires an origin heuristic");
                }
                bf->add_hash(hash, g - originHeuristicEnv->HCost(frontierState, origin));
            }
        } else {
            // g=0 frontier roots have an exact zero error. Other callers must
            // supply an origin environment so shadow consistency remains exact.
            bf->add_hash(hash, 0.0);
        }
    }

    bool PruneByConsistentErrorBound(const state &curr, const state &storedOrigin,
                                     double g, int upperBound,
                                     const BiHSBloomFilter<state> *storedBf) {
        if (!storedBf || !storedBf->has_min_error()) {
            return false;
        }
        if (activeLevelContext) GetLevelStat(static_cast<int>(std::llround(g))).consistencyChecks++;
        const double lowerBound = g + env.HCost(curr, storedOrigin) +
                                  storedBf->get_min_error();
        if (!fgreater(lowerBound, static_cast<double>(upperBound))) {
            return false;
        }
        LevelStat *level = activeLevelContext
            ? &GetLevelStat(static_cast<int>(std::llround(g))) : nullptr;
        if (useConsistentErrorBound) {
            if (level) level->actualConsistencyPruned++;
            UpdateNextSearchBound(static_cast<int>(std::ceil(lowerBound)));
            return true;
        }
        if (level) level->shadowConsistencyWouldPrune++;
        return false;
    }

    template<class Candidate>
    bool VisitExactCandidates(state &curr, state &goal, uint64_t currHash, int depth,
                                     int targetDepth, int upperBound, BiHSBloomFilter<state>* bf,
                                     std::vector<action> &movesSoFar,
                                     std::vector<action> &actionScratch,
                                     Candidate &accept,
                                     action lastMove, size_t typeIndex, size_t typeCount) {

        RecordVisit(depth);
        const double heuristic = env.HCost(curr, goal);
        const int f_value = static_cast<int>(std::ceil(heuristic)) + depth;
        if (f_value > upperBound) {
            GetLevelStat(depth).basePruned++;
            UpdateNextSearchBound(f_value);
            return false;
        }

        if (depth == targetDepth) {
            LevelStat &level = GetLevelStat(depth);
            if (bf) level.bloomChecks++;
            if (HashMatchesType(currHash, typeIndex, typeCount) && (!bf || bf->maybe_contains_hash(currHash))) {
                return accept(currHash, curr, movesSoFar, heuristic);
            }
            if (bf) level.bloomRejected++;
            return false;
        }

        actionScratch.clear();
        LoadActions(curr, actionScratch, depth, true, lastMove, legacyMatching);
        std::vector<action> moves = actionScratch;

        for (const action &a : moves) {
            uint64_t nextHash = currHash;
            if ((!legacyMatching || bf) && BiHSBloomHelper::StateFingerprint<state, action>::incremental) {
                nextHash = BiHSBloomHelper::StateFingerprint<state, action>::apply(currHash, curr, a);
            }
            env.ApplyAction(curr, a);
            if ((!legacyMatching || bf) && !BiHSBloomHelper::StateFingerprint<state, action>::incremental) {
                nextHash = BiHSBloomHelper::StateFingerprint<state, action>::hash(curr);
            }
            movesSoFar.push_back(a);
            RecordAccepted(depth);

            const bool found = VisitExactCandidates(curr, goal, nextHash, depth + 1, targetDepth,
                                                    upperBound, bf, movesSoFar, actionScratch,
                                                    accept, a, typeIndex, typeCount);

            // restore
            action inv = a;
            env.InvertAction(inv);
            env.ApplyAction(curr, inv);
            movesSoFar.pop_back();
            if (found) return true;
        }
        return false;
    }

    template<class Candidate>
    bool VisitExactCandidates(state start, state &goal, int targetDepth, int upperBound,
                              BiHSBloomFilter<state>* bf, Candidate &accept,
                              size_t typeIndex, size_t typeCount)
    {
        scanStats.materializationScans++;
        BeginLevelScan(LevelPhase::MATERIALIZATION, start == searchStart,
                       targetDepth, upperBound, scanStats.materializationScans);
        if (legacyMatching)
            BiHSBloomHelper::clear_goal(env, 0);
        else
            BiHSBloomHelper::store_goal(env, goal, 0);

        const uint64_t startHash = legacyMatching && !bf ? 0
                                 : BiHSBloomHelper::StateFingerprint<state, action>::hash(start);
        RecordVisit(0);
        const double rootHeuristic = legacyMatching || targetDepth == 0 ? env.HCost(start, goal) : 0;
        if (legacyMatching && fgreater(rootHeuristic, upperBound)) {
            GetLevelStat(0).basePruned++;
            UpdateNextSearchBound(static_cast<int>(std::ceil(rootHeuristic)));
            return false;
        }
        if (targetDepth == 0) {
            LevelStat &level = GetLevelStat(0);
            if (bf) level.bloomChecks++;
            if (HashMatchesType(startHash, typeIndex, typeCount) &&
                (!bf || bf->maybe_contains_hash(startHash)) && rootHeuristic <= upperBound) {
                return accept(startHash, start, std::vector<action>{}, rootHeuristic);
            }
            if (bf) level.bloomRejected++;
            return false;
        }
        std::vector<action> moves;
        std::vector<action> actionScratch;
        std::vector<action> movesSoFar;
        movesSoFar.reserve(targetDepth);

        LoadActions(start, moves, 0, false, action{}, legacyMatching);

        for (const action &a : moves) {
            uint64_t nextHash = startHash;
            if ((!legacyMatching || bf) && BiHSBloomHelper::StateFingerprint<state, action>::incremental) {
                nextHash = BiHSBloomHelper::StateFingerprint<state, action>::apply(startHash, start, a);
            }
            env.ApplyAction(start, a);
            if ((!legacyMatching || bf) && !BiHSBloomHelper::StateFingerprint<state, action>::incremental) {
                nextHash = BiHSBloomHelper::StateFingerprint<state, action>::hash(start);
            }
            movesSoFar.push_back(a);
            RecordAccepted(0);

            const bool found = VisitExactCandidates(start, goal, nextHash, 1, targetDepth,
                                                    upperBound, bf, movesSoFar, actionScratch,
                                                    accept, a, typeIndex, typeCount);

            action inv = a;
            env.InvertAction(inv);
            env.ApplyAction(start, inv);
            movesSoFar.pop_back();
            if (found) return true;
        }

        return false;
    }

    PathExtractionResult MatchExactBatches(state &storedOrigin, state &oppositeOrigin,
                                              int storedDepth, int oppositeDepth, bool storeForward,
                                              BiHSBloomFilter<state>* bf, size_t typeIndex,
                                              size_t typeCount, bool scanEmpty)
    {
        const int upperBound = storedDepth + oppositeDepth;
        const size_t capacity = GetExactStateCapacity();
        ExactStateTable batch(&peakExactStoredStates);
        std::vector<LegacyCandidate> orderedBatch;
        if (bf && !legacyMatching) batch.reserve(std::min(bf->get_n_inserted(), capacity));
        size_t largestBatch = 0;
        StateWithPath intersection;

        auto batchSize = [&] { return legacyMatching ? orderedBatch.size() : batch.size(); };
        auto matchBatch = [&](bool full) {
            largestBatch = std::max(largestBatch, batchSize());
            if (legacyMatching)
                ++(full ? scanStats.tableFullBackwardScans : scanStats.endCycleBackwardScans);
            intersection = FindFrontierIntersection(oppositeOrigin, storedOrigin, oppositeDepth,
                                                    upperBound, batch, orderedBatch,
                                                    storeForward, typeIndex, typeCount);
            return !intersection.second.empty();
        };
        auto matchFullBatch = [&] {
            // The materialization DFS resumes with its own counters after the backward scan.
            const bool direction = activeLevelForward;
            const uint64_t scan = activeLevelScanOrdinal;
            auto indices = std::move(activeLevelIndices);
            const bool found = matchBatch(true);
            BeginLevelScan(LevelPhase::MATERIALIZATION, direction, storedDepth, upperBound, scan);
            activeLevelIndices = std::move(indices);
            if (!legacyMatching) BiHSBloomHelper::store_goal(env, oppositeOrigin, 0);
            if (!found) {
                orderedBatch.clear();
                batch.Clear();
            }
            return found;
        };
        auto accept = [&](uint64_t hash, const state &candidate, const std::vector<action> &path,
                          double heuristic) {
            if (legacyMatching) {
                const double error = storedDepth - env.HCost(candidate, storedOrigin);
                orderedBatch.push_back({{candidate, path}, heuristic, error});
                peakExactStoredStates = std::max(peakExactStoredStates, orderedBatch.size());
                return orderedBatch.size() == capacity && matchFullBatch();
            }
            if (batch.size() == capacity) {
                if (batch.Find(hash, candidate)) return false;
                if (matchFullBatch()) return true;
            }
            batch.InsertIfAbsent(hash, candidate, path);
            return false;
        };

        if (!VisitExactCandidates(storedOrigin, oppositeOrigin, storedDepth, upperBound, bf,
                                  accept, typeIndex, typeCount) &&
            (batchSize() || (scanEmpty && !legacyMatching))) {
            matchBatch(false);
        }
        const size_t matched = intersection.second.empty() ? 0 : 1;
        return {std::move(intersection.second), storeForward ? largestBatch : matched,
                storeForward ? matched : largestBatch};
    }

    PathExtractionResult MatchFrontiers(state &start, state &goal,
                                    int forwardDepth, int backwardDepth,
                                    BiHSBloomFilter<state>* bf,
                                    RecoverySide side,
                                    size_t typeIndex = 0, size_t typeCount = 1)
    {
        if (side == RecoverySide::Forward) {
            return MatchExactBatches(start, goal, forwardDepth, backwardDepth, true,
                                        bf, typeIndex, typeCount, true);
        }
        return MatchExactBatches(goal, start, backwardDepth, forwardDepth, false,
                                    bf, typeIndex, typeCount, true);
    }

    struct Frame {
        std::vector<action> acts;
        uint64_t hash = 0;
        size_t next = 0;
        action last;
        bool has_last;

        Frame(uint64_t hash) : hash(hash), next(0), last{}, has_last(false) {}

        Frame(action lastAction, uint64_t hash) : hash(hash), next(0), last(lastAction), has_last(true) {}
    };

    void LoadFrameActions(Frame &f, const state &curr, std::vector<action> &scratch,
                          int depth, bool countReverseMove = false) {
        scratch.clear();
        LoadActions(curr, scratch, depth, f.has_last, f.last, countReverseMove);
        f.acts = scratch;
        f.next = 0;
    }

    StateWithPath JoinPaths(const state &meeting, const std::vector<action> &storedPath,
                           const std::vector<action> &oppositePath, bool storedStatesAreForward) {
        const auto &fromStart = storedStatesAreForward ? storedPath : oppositePath;
        const auto &fromGoal = storedStatesAreForward ? oppositePath : storedPath;
        std::vector<action> fullPath;
        fullPath.reserve(fromStart.size() + fromGoal.size());
        fullPath.insert(fullPath.end(), fromStart.begin(), fromStart.end());
        for (auto it = fromGoal.rbegin(); it != fromGoal.rend(); ++it) {
            action inverse = *it;
            env.InvertAction(inverse);
            fullPath.push_back(inverse);
        }
        return StateWithPath{meeting, std::move(fullPath)};
    }

    const StateWithPath *CheckLegacyCandidates(const state &curr, const state &storedOrigin,
            const state &oppositeOrigin, int depth, int storedDepth, int upperBound,
            std::vector<LegacyCandidate> &batch, std::vector<LegacyCandidate> &removed) {
        const int backwardLimit = upperBound - storedDepth - 1;
        for (size_t index = batch.size(); index != 0;) {
            --index;
            auto &candidate = batch[index];
            if (curr == candidate.stored.first && depth + storedDepth <= upperBound)
                return &candidate.stored;

            const double towardStoredOrigin = env.HCost(curr, storedOrigin);
            const double forwardCost = storedDepth + candidate.heuristic;
            const double backwardCost = depth + towardStoredOrigin;
            double lower = std::max(forwardCost, backwardCost);
            if (useConsistentErrorBound) {
                const double error = depth - env.HCost(curr, oppositeOrigin);
                lower = std::max(forwardCost + error, backwardCost + candidate.error);
            }
            if (useFrontToFrontBound) {
                lower = std::max(lower, depth + storedDepth
                                        + env.HCost(curr, candidate.stored.first));
            }
            if (depth > backwardLimit || fgreater(lower, upperBound)) {
                // Legacy IDTHS scans in reverse order, removes by swapping
                // with the back, and appends the removed entries on return.
                removed.push_back(std::move(candidate));
                if (index + 1 != batch.size()) candidate = std::move(batch.back());
                batch.pop_back();
                UpdateNextSearchBound(static_cast<int>(std::ceil(lower)));
            }
        }
        return nullptr;
    }

    StateWithPath FindFrontierIntersection(
        state &start,
        state &goal,
        int targetDepth,
        int upperBound,
        ExactStateTable &states,
        std::vector<LegacyCandidate> &orderedBatch,
        bool storedStatesAreForward,
        size_t typeIndex = 0,
        size_t typeCount = 1)
    {
        scanStats.intersectionScans++;
        BeginLevelScan(LevelPhase::INTERSECTION, start == searchStart,
                       targetDepth, upperBound, scanStats.intersectionScans);
        if (legacyMatching)
            BiHSBloomHelper::clear_goal(env, 0);
        else
            BiHSBloomHelper::store_goal(env, goal, 0);

        std::unique_ptr<environment> pairwiseEnv;
        std::vector<const StateWithPath *> candidates;
        std::vector<size_t> activeAtDepth;
        if (useFrontToFrontBound && targetDepth > 0 && !states.empty()) {
            // STP's cached-goal heuristic ignores its second argument.
            pairwiseEnv.reset(new environment(env));
            BiHSBloomHelper::clear_goal(*pairwiseEnv, 0);
            candidates = states.CandidatePointers();
            activeAtDepth.resize(targetDepth);
        }
        const int storedDepth = upperBound - targetDepth;

        std::vector<std::vector<LegacyCandidate>> removedAtDepth(legacyMatching ? targetDepth + 1 : 0);
        std::vector<Frame> st;
        st.reserve(targetDepth + 1);
        std::vector<action> movesSoFar;
        movesSoFar.reserve(targetDepth);
        std::vector<action> actionScratch;
        state curr = start;
        uint64_t currHash = legacyMatching ? 0
                          : BiHSBloomHelper::StateFingerprint<state, action>::hash(start);
        st.emplace_back(currHash);

        auto backtrack = [&] {
            if (legacyMatching) {
                auto &removed = removedAtDepth[st.size() - 1];
                for (auto &candidate : removed) orderedBatch.push_back(std::move(candidate));
                removed.clear();
            }
            if (st.size() == 1) return false;
            const action undo = st.back().last;
            st.pop_back();
            env.UndoAction(curr, undo);
            movesSoFar.pop_back();
            currHash = st.back().hash;
            return true;
        };

        while (!st.empty()) {
            Frame &f = st.back();
            int depth = (int)st.size() - 1;
            const bool entered = f.next == 0 && f.acts.empty();
            if (entered) RecordVisit(depth);

            if (legacyMatching) {
                if (entered) {
                    const auto *match = CheckLegacyCandidates(curr, goal, start, depth, storedDepth,
                                                              upperBound, orderedBatch, removedAtDepth[depth]);
                    if (match) return JoinPaths(curr, match->second, movesSoFar, storedStatesAreForward);
                    if (orderedBatch.empty()) {
                        if (!backtrack()) break;
                        continue;
                    }
                }
            } else {
                const int fValue = static_cast<int>(std::ceil(env.HCost(curr, goal))) + depth;
                if (fValue > upperBound) {
                    GetLevelStat(depth).basePruned++;
                    UpdateNextSearchBound(fValue);
                    if (!backtrack()) break;
                    continue;
                }
                if (depth == targetDepth) {
                    auto &level = GetLevelStat(depth);
                    level.bloomChecks++;
                    const auto *match = HashMatchesType(currHash, typeIndex, typeCount)
                                      ? states.Find(currHash, curr) : nullptr;
                    if (match && pairwiseEnv && depth > 0) {
                        const auto activeEnd = candidates.begin() + activeAtDepth[depth - 1];
                        if (std::find(candidates.begin(), activeEnd, match) == activeEnd)
                            match = nullptr;
                    }
                    if (match) return JoinPaths(curr, match->second, movesSoFar, storedStatesAreForward);
                    level.bloomRejected++;
                    if (!backtrack()) break;
                    continue;
                }
            }

            if (entered) {
                if (pairwiseEnv) {
                    // Swap rejected entries out of the active prefix. A sibling
                    // restores the full parent prefix by using the parent's count.
                    size_t active = depth == 0 ? candidates.size() : activeAtDepth[depth - 1];
                    size_t i = 0;
                    while (i < active) {
                        const double lower = depth + storedDepth +
                            pairwiseEnv->HCost(curr, candidates[i]->first);
                        if (fgreater(lower, upperBound))
                            std::swap(candidates[i], candidates[--active]);
                        else
                            ++i;
                    }
                    activeAtDepth[depth] = active;
                    if (active == 0) {
                        // Skipped descendants can hide an intermediate f value.
                        UpdateNextSearchBound(upperBound + 1);
                        if (!backtrack()) break;
                        continue;
                    }
                }
                LoadFrameActions(f, curr, actionScratch, depth, legacyMatching);
            }

            // If exhausted actions, backtrack
            if (f.next >= f.acts.size()) {
                if (!backtrack()) break;
                continue;
            }

            // Otherwise expand next child
            action a = f.acts[f.next++];
            uint64_t nextHash = currHash;
            if (!legacyMatching && BiHSBloomHelper::StateFingerprint<state, action>::incremental) {
                nextHash = BiHSBloomHelper::StateFingerprint<state, action>::apply(currHash, curr, a);
            }
            env.ApplyAction(curr, a);
            if (!legacyMatching && !BiHSBloomHelper::StateFingerprint<state, action>::incremental) {
                nextHash = BiHSBloomHelper::StateFingerprint<state, action>::hash(curr);
            }
            currHash = nextHash;
            movesSoFar.push_back(a);
            RecordAccepted(depth);
            st.emplace_back(a, currHash); // child frame "remembers" last action
        }

        return StateWithPath{};
    }

    void BuildBloomFrontier(
        state &start,
        state &goal,
        int targetDepth,
        int upperBound,
        BiHSBloomFilter<state>* oldBf,
        BiHSBloomFilter<state>* newBf,
        size_t typeIndex = 0,
        size_t typeCount = 1)
    {
        BiHSBloomHelper::store_goal(env, goal, 0);
        std::unique_ptr<environment> originHeuristicEnv;
        originHeuristicEnv.reset(new environment(env));
        state mutableOrigin = start;
        BiHSBloomHelper::store_goal(*originHeuristicEnv, mutableOrigin, 0);

        std::vector<Frame> st;
        st.reserve(targetDepth + 1);
        std::vector<action> actionScratch;
        state curr = start;
        uint64_t currHash = BiHSBloomHelper::StateFingerprint<state, action>::hash(start);
        st.emplace_back(currHash);

        while (!st.empty()) {
            Frame &f = st.back();
            int depth = (int)st.size() - 1;
            if (f.next == 0 && f.acts.empty()) RecordVisit(depth);

            int f_value = static_cast<int>(std::ceil(env.HCost(curr, goal))) + depth;
            if (f_value > upperBound) {
                GetLevelStat(depth).basePruned++;
                UpdateNextSearchBound(f_value);

                // backtrack
                if (st.size() == 1) break;

                action undo = f.last;
                st.pop_back();
                env.UndoAction(curr, undo);
                currHash = st.back().hash;
                continue;
            }

            if (PruneByConsistentErrorBound(curr, goal, depth, upperBound, oldBf)) {
                if (st.size() == 1) break;

                action undo = f.last;
                st.pop_back();
                env.UndoAction(curr, undo);
                currHash = st.back().hash;
                continue;
            }

            // Target depth: add to Bloom and backtrack (don’t expand deeper)
            if (depth == targetDepth) {
                LevelStat &level = GetLevelStat(depth);
                level.bloomChecks++;
                if (HashMatchesType(currHash, typeIndex, typeCount) &&
                    (!oldBf || oldBf->maybe_contains_hash(currHash))) {
                    AddFrontierState(newBf, currHash, curr, start, depth,
                                     originHeuristicEnv.get());
                    level.frontierInserted++;
                } else {
                    level.bloomRejected++;
                }

                if (st.size() == 1) break;
                action undo = f.last;
                st.pop_back();
                env.UndoAction(curr, undo);
                currHash = st.back().hash;
                continue;
            }

            // If we just arrived to this frame, generate actions once
            if (f.next == 0 && f.acts.empty()) {
                LoadFrameActions(f, curr, actionScratch, depth);
            }

            // If exhausted actions, backtrack
            if (f.next >= f.acts.size()) {
                if (st.size() == 1) break;
                action undo = f.last;
                st.pop_back();
                env.UndoAction(curr, undo);
                currHash = st.back().hash;
                continue;
            }

            // Otherwise expand next child
            action a = f.acts[f.next++];
            uint64_t nextHash = currHash;
            if (BiHSBloomHelper::StateFingerprint<state, action>::incremental) {
                nextHash = BiHSBloomHelper::StateFingerprint<state, action>::apply(currHash, curr, a);
            }
            env.ApplyAction(curr, a);
            if (!BiHSBloomHelper::StateFingerprint<state, action>::incremental) {
                nextHash = BiHSBloomHelper::StateFingerprint<state, action>::hash(curr);
            }
            currHash = nextHash;
            RecordAccepted(depth);
            st.emplace_back(a, currHash); // child frame "remembers" last action
        }
    }

    BiHSBloomFilter<state>* GetBloomOfStatesInBloomAtDepth(state start, state goal, int depth, int upperBound, BiHSBloomFilter<state>* oldBf, size_t typeIndex = 0, size_t typeCount = 1) {

        const bool isForward = start == searchStart;
        BeginLevelScan(LevelPhase::FRONTIER, isForward, depth, upperBound,
                       isForward ? scanStats.forwardBloomScans : scanStats.backwardBloomScans);
        BiHSBloomFilter<state> *bf = nullptr;
        InitBloom(bf, oldBf);
        this->nodeExpanded = 0;
        uint64_t startHash = BiHSBloomHelper::StateFingerprint<state, action>::hash(start);

        if (depth == 0) {
            RecordVisit(0);
            LevelStat &level = GetLevelStat(0);
            level.bloomChecks++;
            if (HashMatchesType(startHash, typeIndex, typeCount) &&
                (!oldBf || oldBf->maybe_contains_hash(startHash))) {
                AddFrontierState(bf, startHash, start, start, 0);
                level.frontierInserted++;
            } else {
                level.bloomRejected++;
            }
            return bf;
        }

        BuildBloomFrontier(start, goal, depth, upperBound, oldBf, bf, typeIndex, typeCount);



        return bf;
    }

    // Resume a single depth-first frontier traversal and stop only after the
    // current frontier state has been inserted and the Bloom occupancy reaches
    // q_stop. The saved stack/curr state is the continuation cursor for the
    // next batch, so every feasible frontier state is visited without
    // restarting the forward scan or skipping the state at a batch boundary.
    size_t ChooseTypeCount(size_t forwardInserted, size_t backwardInserted) const {
        if (forwardInserted == 0 || backwardInserted == 0 || min_items <= 0) {
            return 1;
        }

        double load = std::sqrt(static_cast<double>(forwardInserted) *
                                static_cast<double>(backwardInserted)) /
                      static_cast<double>(min_items);
        if (load <= static_cast<double>(type_split_target_load)) {
            return 1;
        }

        size_t typeCount = static_cast<size_t>(std::ceil(load / static_cast<double>(type_split_target_load)));
        return std::max<size_t>(2, std::min(typeCount, static_cast<size_t>(max_type_splits)));
    }

    std::vector<action> SolveAtDepthByTypesFromSeed(state start, state &goal,
                                                    int forwardDepth, int backwardDepth,
                                                    std::unique_ptr<BiHSBloomFilter<state>> seed,
                                                    size_t typeCount) {
        if (!seed) {
            return {};
        }

        int upperBound = forwardDepth + backwardDepth;
        for (size_t typeIndex = 0; typeIndex < typeCount; ++typeIndex) {
            scanStats.forwardBloomScans++;
            scanStats.typeSplitScans++;
            std::unique_ptr<BiHSBloomFilter<state>> typedForward(
                GetBloomOfStatesInBloomAtDepth(start, goal, forwardDepth, upperBound,
                                               seed.get(), typeIndex, typeCount));

            iterStats.push_back({
                forwardDepth + backwardDepth,
                static_cast<int>(typeIndex),
                typedForward->get_n_inserted(),
                typedForward->get_n_unique(),
                typedForward->estimate_fp(),
                typedForward->get_bits_set(),
                typedForward->get_k(),
                typedForward->get_fill_ratio(),
                typedForward->expected_fill_ratio(),
                0,
                0,
                0,
                true,
                typeIndex,
                typeCount,
                scanStats.boundCycles,
                forwardDepth,
                backwardDepth,
                scanStats.forwardBloomScans,
                scanStats.backwardBloomScans,
                scanStats.typeSplitScans,
                firstForwardNodeExpanded,
                firstBackwardNodeExpanded,
                nextSearchBound,
                true,
                nodeExpanded,
                totalNodesExpanded
            });

            if (typedForward->get_n_inserted() == 0) {
                continue;
            }

            // The typed pass already restricted insertions to the seed and this type.
            // Keep the seed for the next type and release the second filter before recovery.
            typedForward.reset();
            PathExtractionResult extraction =
                MatchExactBatches(start, goal, forwardDepth, backwardDepth, true,
                                     seed.get(), typeIndex, typeCount, false);

            if (!iterStats.empty()) {
                iterStats.back().materializedForwardStates = extraction.forwardStates;
                iterStats.back().materializedBackwardStates = extraction.backwardStates;
                iterStats.back().materializedTotalStates =
                    extraction.forwardStates + extraction.backwardStates;
            }

            if (!extraction.path.empty()) {
                return extraction.path;
            }
        }

        return {};
    }

    std::vector<action> SolveAtDepth(state start, state &goal, int forwardDepth, int backwardDepth,
                                    size_t typeIndex = 0, size_t typeCount = 1) {
        std::unique_ptr<BiHSBloomFilter<state>> bf;
        std::vector<action> path;
        int upperBound = forwardDepth + backwardDepth; // We know f value from node to goal cant be bigger then Df + Db
        FrontierEstimate forward, backward;
        RecoverySide side = RecoverySide::Forward;

        if (typeCount == 1) {
            firstForwardNodeExpanded = 0;
            firstBackwardNodeExpanded = 0;
        }

        for (int i = 0; bloomFilterBytes != 0; i++) {
            if (typeCount > 1) ++scanStats.typeSplitScans;
            if (i % 2 == 0){
                scanStats.forwardBloomScans++;
                bf.reset(GetBloomOfStatesInBloomAtDepth(start, goal, forwardDepth, upperBound,
                                                        bf.get(), typeIndex, typeCount));
                forward = EstimateFrontier(*bf);
                if(this->firstForwardNodeExpanded == 0)
                    this->firstForwardNodeExpanded = this->nodeExpanded;
            }
            else {
                scanStats.backwardBloomScans++;
                bf.reset(GetBloomOfStatesInBloomAtDepth(goal, start, backwardDepth, upperBound,
                                                        bf.get(), typeIndex, typeCount));
                backward = EstimateFrontier(*bf);
                if(this->firstBackwardNodeExpanded == 0)
                    this->firstBackwardNodeExpanded = this->nodeExpanded;
            }

            iterStats.push_back({
                forwardDepth + backwardDepth,
                i,
                bf->get_n_inserted(),
                bf->get_n_unique(),
                bf->estimate_fp(),
                bf->get_bits_set(),
                bf->get_k(),
                bf->get_fill_ratio(),
                bf->expected_fill_ratio(),
                0,
                0,
                0,
                typeCount > 1,
                typeIndex,
                typeCount,
                scanStats.boundCycles,
                forwardDepth,
                backwardDepth,
                scanStats.forwardBloomScans,
                scanStats.backwardBloomScans,
                scanStats.typeSplitScans,
                firstForwardNodeExpanded,
                firstBackwardNodeExpanded,
                nextSearchBound,
                i % 2 == 0,
                nodeExpanded,
                totalNodesExpanded
            });

            if (bf->get_n_inserted() == 0) {
                return {};
            }

            side = SelectRecoverySide(forward, backward);
            if (side != RecoverySide::None) break;

            // Match the archived Pancake and Rubik fallback after 20 unresolved scans.
            if (convergenceFallback && i >= 20) {
                if (typeCount > 1) {
                    side = forward.insertions <= backward.insertions
                         ? RecoverySide::Forward : RecoverySide::Backward;
                    break;
                }
                bf.reset();
                for (size_t part = 0; part < 8; ++part) {
                    path = SolveAtDepth(start, goal, forwardDepth, backwardDepth, part, 8);
                    if (!path.empty()) return path;
                }
                return {};
            }
            if (i == 1 && typeCount == 1) {
                const size_t partitions = ChooseTypeCount(forward.insertions, backward.insertions);
                if (partitions > 1) {
                    std::cout << "[TYPE] Splitting depth " << (forwardDepth + backwardDepth)
                              << " into " << partitions << " hash types"
                              << " (Ff=" << forward.insertions
                              << ", Fb=" << backward.insertions
                              << ", min_items=" << this->min_items << ")\n" << std::flush;
                    return SolveAtDepthByTypesFromSeed(start, goal, forwardDepth, backwardDepth,
                                                       std::move(bf), partitions);
                }
            }
        }

        PathExtractionResult extraction = MatchFrontiers(start, goal, forwardDepth, backwardDepth,
                                                         bf.get(), side, typeIndex, typeCount);
        path = extraction.path;
        if (!iterStats.empty()) {
            iterStats.back().materializedForwardStates = extraction.forwardStates;
            iterStats.back().materializedBackwardStates = extraction.backwardStates;
            iterStats.back().materializedTotalStates = extraction.forwardStates + extraction.backwardStates;
        }

        return path;
    }

    std::vector<action> GetPath(state start, state goal) {
        totalNodesExpanded = 0;
        totalNodesGenerated = 0;
        peakExactStoredStates = 0;
        iterStats.clear();
        levelStats.clear();
        activeLevelIndices.clear();
        scanStats = ScanStats{};
        boundStats.clear();
        bloomFilterOrdinal = 0;
        searchStart = start;
        searchGoal = goal;
        activeLevelContext = false;
        if (start == goal) return {};

        int distance;
        if (legacyMatching) {
            BiHSBloomHelper::clear_goal(env, 0);
            distance = std::max(1, static_cast<int>(std::ceil(env.HCost(start, goal))));
        } else {
            BiHSBloomHelper::store_goal(env, goal, 0);
            const int fh = env.HCost(start, goal);
            BiHSBloomHelper::store_goal(env, start, 0);
            const int bh = env.HCost(goal, start);
            distance = std::max(fh, bh);
        }
        const SplitInput initial{distance, -1, 0, 0, 0, 0, 0};
        int forwardDepth = std::max(0, std::min(distance, splitDepth(initial)));
        int backwardDepth = distance - forwardDepth;

        for (;;) {
            const int currentBound = forwardDepth + backwardDepth;
            ResetNextSearchBound(currentBound);
            scanStats.boundCycles++;
            const size_t firstLevel = levelStats.size();
            const uint64_t intersectionsBefore = scanStats.intersectionScans;
            const uint64_t materializationsBefore = scanStats.materializationScans;

            std::vector<action> path = SolveAtDepth(start, goal, forwardDepth, backwardDepth);
            if (legacyMatching && path.empty() && scanStats.intersectionScans == intersectionsBefore &&
                scanStats.materializationScans != materializationsBefore)
                scanStats.onlyForwardEmptyCycles++;

            uint64_t forwardWork = 0;
            uint64_t backwardWork = 0;
            uint64_t firstExactIntersection = 0;
            for (size_t level = firstLevel; level < levelStats.size(); ++level) {
                const auto &stat = levelStats[level];
                auto &work = stat.isForward ? forwardWork : backwardWork;
                work += stat.expanded;
                if (bloomFilterBytes == 0 && !stat.isForward) {
                    if (firstExactIntersection == 0) firstExactIntersection = stat.scanOrdinal;
                    if (stat.scanOrdinal == firstExactIntersection) firstBackwardNodeExpanded += stat.expanded;
                }
            }
            // Exact-only mode has one forward materialization that pauses for
            // the backward intersection scan of each batch.
            if (bloomFilterBytes == 0) firstForwardNodeExpanded = forwardWork;

            const int nextBound = path.empty() ? GetNextSearchBound(currentBound) : -1;
            boundStats.push_back({scanStats.boundCycles, currentBound, forwardDepth, backwardDepth,
                                  forwardWork, backwardWork, firstForwardNodeExpanded,
                                  firstBackwardNodeExpanded, nextBound, totalNodesExpanded});

            if (!path.empty()) {
                SanityCheck(start, goal, path);
                return path;
            }
            const SplitInput split{nextBound, currentBound, forwardDepth, firstForwardNodeExpanded,
                                   firstBackwardNodeExpanded, forwardWork, backwardWork};
            forwardDepth = std::max(0, std::min(nextBound, splitDepth(split)));
            backwardDepth = nextBound - forwardDepth;
        }
    }

private:
    void ResetNextSearchBound(int currentBound) {
        this->currentSearchBound = currentBound;
        this->nextSearchBound = -1;
    }

    void UpdateNextSearchBound(int fValue) {
        if (fValue <= this->currentSearchBound) {
            return;
        }
        if (this->nextSearchBound == -1 || fValue < this->nextSearchBound) {
            this->nextSearchBound = fValue;
        }
    }

    int GetNextSearchBound(int currentBound) const {
        if (this->nextSearchBound > currentBound) {
            return this->nextSearchBound;
        }
        if (legacyMatching && bloomFilterBytes == 0)
            throw std::runtime_error("Legacy IDTHS round produced no larger next bound");
        return currentBound + 2;
    }

    const SplitFunction splitDepth;
    const bool legacyMatching;
    size_t memoryBudgetBytes = 0;
    size_t bloomFilterBytes = 0;
    size_t exactStateCapacity = 0;
    size_t peakExactStoredStates = 0;
    size_t min_items;

    uint64_t  firstForwardNodeExpanded = 0;
    uint64_t  firstBackwardNodeExpanded = 0;
    uint64_t  nodeExpanded = 0;
    uint64_t totalNodesExpanded = 0;
    uint64_t totalNodesGenerated = 0;
    std::vector<IterationStat> iterStats;
    std::vector<LevelStat> levelStats;
    std::vector<size_t> activeLevelIndices;

    state searchStart{};
    state searchGoal{};
    bool activeLevelContext = false;
    LevelPhase activeLevelPhase = LevelPhase::FRONTIER;
    bool activeLevelForward = true;
    int activeLevelTargetDepth = 0;
    int activeLevelTotalBound = 0;
    uint64_t activeLevelScanOrdinal = 0;

    int currentSearchBound = -1;
    int nextSearchBound = -1;

    bool fixedBloomSeedEnabled = false;
    uint64_t bloomSeedBase = 0;
    uint64_t bloomFilterOrdinal = 0;
    bool useConsistentErrorBound = false;
    bool useFrontToFrontBound = false;
    bool increasingKEnabled = false;
    bool occupancyRecoveryEnabled = false;
    bool convergenceFallback = false;
    int type_split_target_load = 25;
    int max_type_splits = 8;

    ScanStats scanStats;
    std::vector<BoundStat> boundStats;

    environment env;
};

} // namespace unified_idths_bloom
