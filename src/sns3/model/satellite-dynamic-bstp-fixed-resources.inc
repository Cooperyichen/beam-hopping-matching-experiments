#include "satellite-deficit-matching.h"
#include "ns3/satellite-bbframe.h"
#include "ns3/satellite-fwd-link-scheduler.h"
#include "ns3/satellite-orbiter-mac.h"

#include "satellite-global-matching.h"
#include "ns3/satellite-channel.h"
#include "ns3/satellite-ut-phy.h"
#include "ns3/satellite-phy-tx.h"
#include "ns3/satellite-phy-rx.h"
#include <chrono>
#include <sstream>

namespace ns3
{
namespace
{
const Time RESOURCE_SLOT = MilliSeconds(1);
}

uint32_t SatDynamicBstp::s_cardinality = 0;
std::string SatDynamicBstp::s_compatibilityFile;
bool SatDynamicBstp::s_global = false;
bool SatDynamicBstp::s_roundRobin = false;

void
SatDynamicBstp::ConfigureFixedResources(uint32_t cardinality, bool roundRobin, bool global, const std::string& compatibilityFile)
{
    NS_ABORT_MSG_IF(cardinality == 0, "Matching cardinality must be positive");
    s_cardinality = cardinality;
    s_roundRobin = roundRobin;
    s_global = global;
    s_compatibilityFile = compatibilityFile;
    NS_ABORT_MSG_IF(!global && !compatibilityFile.empty(), "Compatibility file requires global mode");
}

void
SatDynamicBstp::PrepareFixedResources()
{
    auto topology = Singleton<SatTopology>::Get();
    NS_ABORT_MSG_IF(topology->GetNOrbiterNodes() != 1 || m_resources.empty(),
                    "Fixed-resource mode requires one satellite and installed forward beams");
    auto satellite = topology->GetOrbiterNode(0);
    auto device = DynamicCast<SatOrbiterNetDevice>(satellite->GetDevice(0));
    NS_ABORT_MSG_IF(!device, "Missing orbiter device");
    m_resourceLog.open("resource-cycles.csv");
    m_frameLog.open("usr-frames.csv");
    m_slotLog.open("active-slots.csv");
    NS_ABORT_MSG_IF(!m_resourceLog || !m_frameLog || !m_slotLog, "Cannot open research traces");
    m_resourceLog << "boundary_ns,beam,carrier,arrivals_bits,capacity_bits,debt_before_bits,"
                     "debt_after_bits,planned_bits_per_slot,next_slots,queue_bytes,match_wall_ns\n";
    m_frameLog << "start_ns,end_ns,beam,carrier,frame_used_bytes\n";
    m_slotLog << "start_ns,beam,carrier\n";
    for (auto& [beam, state] : m_resources)
    {
        auto mac = DynamicCast<SatOrbiterMac>(device->GetUserMac(beam));
        NS_ABORT_MSG_IF(!mac || !mac->GetFwdScheduler() ||
                            !topology->GetOrbiterUserLlc(satellite, beam),
                        "Missing user MAC, LLC or scheduler for beam " << beam);
        if (s_global)
        {
            auto tx = device->GetUserPhy(beam)->GetPhyTx();
            auto channel = tx->GetChannel();
            NS_ABORT_MSG_IF(channel->GetFrequencyId() != state.carrier, "Unexpected home frequency");
            m_channels[state.carrier] = channel;
            m_transmitters[beam] = tx;
        }
        auto scheduler = mac->GetFwdScheduler();
        state.frameDuration = scheduler->GetDefaultFrameDuration();
        state.guardTime = mac->GetGuardTime();
        mac->SetHoppingSlot(RESOURCE_SLOT);
        state.payloadBits = scheduler->GetDefaultFramePayloadBits();
        const auto duration = state.frameDuration.GetNanoSeconds();
        NS_ABORT_MSG_IF(duration <= 0 || state.payloadBits == 0 ||
                            RESOURCE_SLOT.GetNanoSeconds() / duration < 3,
                        "Expected at least three normal frame times per slot");
        // The slot grid begins one nanosecond after the controller boundary.
        state.plannedBits = ((RESOURCE_SLOT.GetNanoSeconds() - 1) / duration) * state.payloadBits;
        const bool connected = mac->TraceConnectWithoutContext(
            "BBFrameTxTrace", MakeCallback(&SatDynamicBstp::ObserveFrame, this, beam));
        NS_ABORT_MSG_IF(!connected, "Unable to attach user MAC trace");
    }
    if (s_global)
    {
        if (!s_compatibilityFile.empty())
        {
            std::ifstream input(s_compatibilityFile);
            NS_ABORT_MSG_IF(!input, "Cannot open compatibility file");
            std::string line;
            while (std::getline(input, line))
            {
                std::istringstream fields(line);
                uint32_t beam, carrier;
                std::string extra;
                NS_ABORT_MSG_IF(!(fields >> beam >> carrier) || fields >> extra ||
                                    !m_resources.count(beam) || !m_channels.count(carrier),
                                "Invalid compatibility row: " << line);
                m_compatible[beam].push_back(carrier);
            }
            NS_ABORT_MSG_IF(m_compatible.size() != m_resources.size(), "Missing cell compatibility");
        }
        auto users = topology->GetUtNodes();
        for (auto it = users.Begin(); it != users.End(); ++it)
        {
            auto rx = topology->GetUtPhy(*it)->GetPhyRx();
            m_receivers[rx->GetBeamId()].push_back(rx);
        }
    }
}

void
SatDynamicBstp::ObserveFrame(uint32_t beam, Ptr<SatBbFrame> frame)
{
    auto& state = m_resources.at(beam);
    const auto now = Simulator::Now();
    const auto slotNs = RESOURCE_SLOT.GetNanoSeconds();
    const auto slotEnd = NanoSeconds((now.GetNanoSeconds() / slotNs + 1) * slotNs);
    // Under the reserved clock, a null frame still represents one real
    // transmission opportunity that was unused for lack of queued data.
    if (now >= state.nextOpportunity && now + state.frameDuration <= slotEnd)
    {
        state.observedBits += state.payloadBits;
        state.nextOpportunity = now + state.frameDuration;
    }
    if (frame)
    {
        auto end = now + frame->GetDuration();
        state.nextOpportunity = std::max(state.nextOpportunity, end);
        m_frameLog << now.GetNanoSeconds() << ',' << (end - state.guardTime).GetNanoSeconds() << ','
                   << beam << ',' << (s_global ? m_transmitters.at(beam)->GetChannel()->GetFrequencyId() : state.carrier) << ',' << frame->GetSpaceUsedInBytes() << '\n';
    }
}

void
SatDynamicBstp::RegenerateFixedResources()
{
    if (!m_resourceLog.is_open())
    {
        PrepareFixedResources();
    }
    const auto satellite = Singleton<SatTopology>::Get()->GetOrbiterNode(0);
    const auto demand = ReadAndResetArrivalBytes();
    std::vector<deficit::Edge> edges;
    std::map<uint32_t, uint64_t> previous;
    std::map<uint32_t, std::vector<uint32_t>> groups;
    for (auto& [beam, state] : m_resources)
    {
        previous[beam] = state.debtBits;
        state.debtBits = deficit::Update(state.debtBits, 8 * demand.at(beam), state.observedBits);
        edges.push_back({beam, state.carrier, state.debtBits, state.plannedBits});
        groups[state.carrier].push_back(beam);
    }
    m_activeSets.clear();
    const auto timerStart = std::chrono::steady_clock::now();
    if (s_global)
    {
        std::vector<uint32_t> carriers;
        for (const auto& entry : m_channels)
        {
            carriers.push_back(entry.first);
        }
        m_slotCarriers.clear();
        auto first = Simulator::Now().GetNanoSeconds() / RESOURCE_SLOT.GetNanoSeconds();
        for (uint32_t slot = 0; slot < m_planSuperframes; ++slot)
        {
            auto preference = carriers;
            std::rotate(preference.begin(), preference.begin() + (first + slot) % carriers.size(),
                        preference.end());
            std::vector<deficit::CellOffer> offers;
            for (const auto& edge : edges)
            {
                NS_ABORT_MSG_IF(edge.plannedBits && edge.debtBits > UINT64_MAX / edge.plannedBits,
                                "Global matching weight overflow");
                auto allowed = preference;
                if (!s_compatibilityFile.empty())
                {
                    const auto& configured = m_compatible.at(edge.beam);
                    std::erase_if(allowed, [&](uint32_t carrier) {
                        return std::find(configured.begin(), configured.end(), carrier) == configured.end();
                    });
                }
                offers.push_back({edge.beam, edge.debtBits * edge.plannedBits, allowed});
            }
            auto& assignment = m_slotCarriers.emplace_back();
            auto& active = m_activeSets.emplace_back();
            for (auto [carrier, beam] : deficit::MatchCompatible(offers, s_cardinality))
            {
                assignment.emplace(beam, carrier);
                active.push_back(beam);
            }
        }
    }
    else if (s_roundRobin)
    {
        NS_ABORT_MSG_IF(s_cardinality > groups.size(), "Round-robin cardinality infeasible");
        std::vector<uint32_t> carriers;
        for (const auto& group : groups)
        {
            carriers.push_back(group.first);
        }
        const auto first = Simulator::Now().GetNanoSeconds() / RESOURCE_SLOT.GetNanoSeconds();
        for (uint32_t slot = 0; slot < m_planSuperframes; ++slot)
        {
            auto& active = m_activeSets.emplace_back();
            for (uint32_t k = 0; k < s_cardinality; ++k)
            {
                auto carrier = carriers[(first + slot + k) % carriers.size()];
                const auto& beams = groups.at(carrier);
                active.push_back(beams[m_roundRobinIndex[carrier]++ % beams.size()]);
            }
        }
    }
    else
    {
        m_activeSets.assign(m_planSuperframes, deficit::Match(edges, s_cardinality));
    }
    const auto wallNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - timerStart).count();
    std::map<uint32_t, uint32_t> counts;
    for (const auto& active : m_activeSets)
    {
        for (auto beam : active)
        {
            ++counts[beam];
        }
    }
    for (auto& [beam, state] : m_resources)
    {
        Ptr<SatLlc> llc = Singleton<SatTopology>::Get()->GetOrbiterUserLlc(satellite, beam);
        const auto queue = llc->GetNBytesInQueue();
        m_resourceLog << Simulator::Now().GetNanoSeconds() << ',' << beam << ',' << state.carrier
                      << ',' << 8 * demand.at(beam) << ',' << state.observedBits << ','
                      << previous.at(beam) << ',' << state.debtBits << ',' << state.plannedBits
                      << ',' << counts[beam] << ',' << queue << ',' << wallNs << '\n';
        state.observedBits = 0;
    }
    m_resourceLog.flush();
    m_frameLog.flush();
    m_slotLog.flush();
}

std::vector<uint32_t>
SatDynamicBstp::GetResourceSlot()
{
    if (m_planIndex == 0)
    {
        RegenerateFixedResources();
    }
    std::vector<uint32_t> next{1};
    for (auto beam : m_activeSets.at(m_planIndex))
    {
        next.push_back(beam);
        auto carrier = m_resources.at(beam).carrier;
        if (s_global)
        {
            carrier = m_slotCarriers.at(m_planIndex).at(beam);
            auto tx = m_transmitters.at(beam);
            auto oldChannel = tx->GetChannel();
            auto newChannel = m_channels.at(carrier);
            if (oldChannel != newChannel)
            {
                for (auto rx : m_receivers.at(beam))
                {
                    oldChannel->RemoveRx(rx);
                    newChannel->AddRx(rx);
                }
                tx->ClearChannel();
                tx->SetChannel(newChannel);
            }
        }
        m_slotLog << Simulator::Now().GetNanoSeconds() << ',' << beam << ','
                  << carrier << '\n';
    }
    m_planIndex = (m_planIndex + 1) % m_planSuperframes;
    return next;
}
} // namespace ns3
