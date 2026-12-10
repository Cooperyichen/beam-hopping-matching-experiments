#ifndef SATELLITE_GLOBAL_MATCHING_H
#define SATELLITE_GLOBAL_MATCHING_H

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace ns3::deficit
{
struct CellOffer
{
    uint32_t beam;
    uint64_t score;
    std::vector<uint32_t> compatibleCarriers;
};

using CarrierAssignment = std::map<uint32_t, uint32_t>;

inline bool
AssignCompatible(uint32_t beam, const std::map<uint32_t, std::vector<uint32_t>>& allowed,
                 CarrierAssignment& assignment, std::set<uint32_t>& visited)
{
    for (auto carrier : allowed.at(beam))
    {
        if (!visited.insert(carrier).second)
        {
            continue;
        }
        auto occupied = assignment.find(carrier);
        if (occupied == assignment.end() ||
            AssignCompatible(occupied->second, allowed, assignment, visited))
        {
            assignment[carrier] = beam;
            return true;
        }
    }
    return false;
}

// The fixed waveform gives a cell the same reserved bits on each compatible
// carrier. Matchable cell sets form a transversal matroid. Greedy selection
// in descending cell score with augmenting-path feasibility is exact.
inline CarrierAssignment
MatchCompatible(std::vector<CellOffer> offers, uint32_t cardinality)
{
    if (cardinality == 0)
    {
        throw std::invalid_argument("Expected positive matching cardinality");
    }
    std::sort(offers.begin(), offers.end(), [](const CellOffer& a, const CellOffer& b) {
        return a.score != b.score ? a.score > b.score : a.beam < b.beam;
    });
    std::map<uint32_t, std::vector<uint32_t>> allowed;
    for (const auto& cell : offers)
    {
        if (!allowed.emplace(cell.beam, cell.compatibleCarriers).second)
        {
            throw std::invalid_argument("Duplicate cell offer");
        }
    }
    CarrierAssignment result;
    for (const auto& cell : offers)
    {
        std::set<uint32_t> visited;
        if (AssignCompatible(cell.beam, allowed, result, visited) && result.size() == cardinality)
        {
            return result;
        }
    }
    throw std::invalid_argument("Infeasible carrier assignment");
}
}
#endif
