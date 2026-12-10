#ifndef SATELLITE_DEFICIT_MATCHING_H
#define SATELLITE_DEFICIT_MATCHING_H

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace ns3::deficit
{

struct Edge
{
    uint32_t beam;
    uint32_t carrier;
    uint64_t debtBits;
    uint64_t plannedBits;
};

inline uint64_t
Update(uint64_t debt, uint64_t arrivals, uint64_t capacity)
{
    if (arrivals >= capacity)
    {
        const auto increase = arrivals - capacity;
        if (increase > std::numeric_limits<uint64_t>::max() - debt)
        {
            throw std::overflow_error("virtual deficit exceeds uint64_t");
        }
        return debt + increase;
    }
    const auto decrease = capacity - arrivals;
    return decrease >= debt ? 0 : debt - decrease;
}

// Each installed footprint has exactly one user carrier. Within a carrier
// only one footprint can be selected. Select one winner per carrier, then
// take the K best winners. This is exact for this partitioned matching graph.
inline std::vector<uint32_t>
Match(const std::vector<Edge>& edges, uint32_t cardinality)
{
    struct Candidate
    {
        uint32_t beam;
        uint64_t weight;
    };
    const auto better = [](const Candidate& lhs, const Candidate& rhs) {
        return lhs.weight != rhs.weight ? lhs.weight > rhs.weight : lhs.beam < rhs.beam;
    };
    std::map<uint32_t, Candidate> bestByCarrier;
    std::set<uint32_t> footprints;
    for (const auto& edge : edges)
    {
        if (!footprints.insert(edge.beam).second)
        {
            throw std::invalid_argument("partitioned matching requires one edge per footprint");
        }
        if (edge.plannedBits != 0 &&
            edge.debtBits > std::numeric_limits<uint64_t>::max() / edge.plannedBits)
        {
            throw std::overflow_error("matching weight exceeds uint64_t");
        }
        Candidate candidate{edge.beam, edge.debtBits * edge.plannedBits};
        auto [it, inserted] = bestByCarrier.emplace(edge.carrier, candidate);
        if (!inserted && better(candidate, it->second))
        {
            it->second = candidate;
        }
    }
    if (cardinality == 0 || cardinality > bestByCarrier.size())
    {
        throw std::invalid_argument("requested cardinality is infeasible for installed carriers");
    }
    std::vector<Candidate> winners;
    for (const auto& [carrier, winner] : bestByCarrier)
    {
        winners.push_back(winner);
    }
    std::partial_sort(winners.begin(), winners.begin() + cardinality, winners.end(), better);
    std::vector<uint32_t> active;
    for (uint32_t i = 0; i < cardinality; ++i)
    {
        active.push_back(winners[i].beam);
    }
    std::sort(active.begin(), active.end());
    return active;
}

} // namespace ns3::deficit

#endif
