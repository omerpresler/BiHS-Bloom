#ifndef BIHS_RUBIK_SWEEPS_20261024_H
#define BIHS_RUBIK_SWEEPS_20261024_H

#include "RubiksCube.h"
#include "Bloom.h"
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// Preserve the stable logical-state fingerprint from the fresh-bytes campaign.
template <>
inline uint64_t BiHSBloomFilter<RubiksState>::stable_fingerprint(const RubiksState &s) {
    uint64_t h = 0;
    for (int p = 0; p < 12; ++p) {
        const int piece = s.edge.GetCubeInLoc(p);
        h ^= zobrist_value<40>(p, piece * 2 + s.edge.GetCubeOrientation(piece));
    }
    for (int p = 0; p < 8; ++p) {
        const int piece = s.corner.GetCubeInLoc(p);
        h ^= zobrist_value<40>(p + 12, piece * 3 + s.corner.GetCubeOrientation(piece));
    }
    return h;
}

struct SweepPDBSpec {
    std::string name;
    std::vector<int> edges, corners;
};

inline std::vector<SweepPDBSpec> SweepPDBTables() {
    return {
        {"c5", {}, {0,1,2,3,4}},
        {"c6", {}, {0,1,2,3,4,5}},
        {"c8", {}, {0,1,2,3,4,5,6,7}},
        {"a5", {1,3,8,9,10}, {}},
        {"b5", {0,2,4,5,6}, {}},
        {"a6", {1,3,8,9,10,11}, {}},
        {"b6", {0,2,4,5,6,7}, {}},
        {"a7", {0,1,3,8,9,10,11}, {}},
        {"b7", {0,1,2,4,5,6,7}, {}}
    };
}

inline std::vector<int> SweepPDBIndices(const std::string &name) {
    if (name == "pdb-5c-5e-5e") return {3,4,0};
    if (name == "pdb-6c-6e-6e") return {5,6,1};
    if (name == "pdb-8c-6e-6e") return {5,6,2};
    if (name == "pdb-8c-7e-7e") return {7,8,2};
    throw std::invalid_argument("Unknown Rubik sweep PDB configuration: " + name);
}

class StrongRubik : public RubiksCube {
    struct Data {
        RubiksCube env;
        RubiksState goal;
        std::vector<std::unique_ptr<RubikPDB>> tables;
        std::vector<std::unique_ptr<RubikArbitraryGoalPDB>> arbitrary;
        uint64_t bytes = 0;

        Data(const std::string &directory, const std::string &configuration) {
            goal.Reset();
            const auto specs = SweepPDBTables();
            for (int index : SweepPDBIndices(configuration)) {
                const auto &spec = specs.at(index);
                tables.emplace_back(new RubikPDB(&env, goal, spec.edges, spec.corners));
                auto *p = tables.back().get();
                if (!p->Load(directory.c_str()) || p->PDB.Size() != p->GetPDBSize() ||
                    p->HCost(goal, goal) != 0)
                    throw std::runtime_error("Missing/incompatible sweep PDB: " + spec.name);
                bytes += (p->GetPDBSize() + 1) / 2;
                arbitrary.emplace_back(new RubikArbitraryGoalPDB(p));
            }
        }
    };
    std::shared_ptr<Data> data;
public:
    StrongRubik(const std::string &directory, const std::string &configuration)
        : data(std::make_shared<Data>(directory, configuration)) {}
    double HCost(const RubiksState &from, const RubiksState &to) const override {
        double result = 0;
        for (const auto &p : data->arbitrary) result = std::max(result, p->HCost(from, to));
        return result;
    }
    double HCost(const RubiksState &from, const RubiksState &to, double) const override {
        return HCost(from, to);
    }
    void StoreGoal(RubiksState&) {}
    uint64_t GetStateHash(const RubiksState &s) const override {
        return BiHSBloomFilter<RubiksState>::stable_fingerprint(s);
    }
    uint64_t PDBBytes() const { return data->bytes; }
};
#endif
