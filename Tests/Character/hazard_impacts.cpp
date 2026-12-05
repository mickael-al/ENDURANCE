#include "EnduranceCharacterHazards.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace Endurance;
namespace
{
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
void run()
{
    const auto meteor = meteorHazard({0, 0, 0}, {0, 1, 0}, {600, -600, 0}, 100, 1);
    const auto foot = colossusHazard({0, 0, 0}, {0, 1, 0}, 130, 2);
    auto response = evaluateHazard(meteor, {0, 0, 0});
    require(response.response == CharacterHazardResponseKind::Fatal &&
        response.hazard == CharacterHazardKind::Meteor, "Direct meteor did not fail");
    require(evaluateHazard(foot, {50, 0, 0}).response == CharacterHazardResponseKind::Fatal,
        "Direct colossus crush did not fail");
    response = evaluateHazard(meteor, {0, 150, 0});
    require(response.response == CharacterHazardResponseKind::Launch,
        "High flyer was killed by an infinite ground cylinder");
    require(evaluateHazard(meteor, {500, 0, 0}).response == CharacterHazardResponseKind::None,
        "Impact reached beyond bounded shock radius");
    const auto near = evaluateHazard(meteor, {50, 0, 0});
    const auto far = evaluateHazard(meteor, {200, 0, 0});
    require(near.response == CharacterHazardResponseKind::Launch && near.velocity.x > 0 &&
        near.velocity.y > 0 && far.strength < near.strength && far.velocity.y < near.velocity.y,
        "Blast lost outward/upward projection or distance falloff");
    for (unsigned i = 0; i < 16; ++i)
    {
        const double angle = i * 6.283185307179586 / 16;
        const glm::dvec3 position(std::cos(angle) * 60, 0, std::sin(angle) * 60);
        const auto launch = evaluateHazard(meteor, position);
        require(launch.response == CharacterHazardResponseKind::Launch && launch.velocity.y > 0 &&
            glm::dot(glm::vec3(position), launch.velocity) > 0,
            "Directional meteor bias pushed a character toward the blast");
    }
    auto distant = meteor;
    distant.position = {1.e12, 0, -1.e12};
    const auto distantResponse = evaluateHazard(distant, distant.position + glm::dvec3(50, 0, 0));
    require(glm::length(near.velocity - distantResponse.velocity) < .001f,
        "Impact precision depends on distance from world origin");
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto infinity = std::numeric_limits<double>::infinity();
    require(evaluateHazard(meteor, {infinity, 0, 0}).response == CharacterHazardResponseKind::None &&
        evaluateHazard(meteor, {0, 0, 0}, nan).response == CharacterHazardResponseKind::None,
        "Malformed character data reached response math");

    CharacterHazards service;
    require(!service.emit(meteor) && service.pending() == 0 && service.unsafeRegions() == 0,
        "An inactive character retained historical impacts");
    service.setEnabled(true);
    require(service.emit(meteor) && service.emit(foot), "Valid impact emission failed");
    require(service.isUnsafe({0, 0, 0}) && !service.isUnsafe({1000, 0, 0}) &&
        !service.isUnsafe({0, 1000, 0}), "Unsafe checkpoint footprint or height invalid");
    CharacterHazard hit;
    require(service.take(hit) && hit.id == 1 && service.take(hit) && hit.id == 2 &&
        !service.take(hit), "Contact mailbox did not preserve order/exactly once delivery");
    service.emit(foot);
    service.clearPending();
    require(service.pending() == 0 && service.isUnsafe({0, 0, 0}),
        "Respawn discarded recent unsafe terrain footprints");
    service.advance(8.1f);
    require(service.unsafeRegions() == 1 && service.isUnsafe({0, 0, 0}),
        "Foot/meteor exclusion lifetimes were conflated");
    service.advance(12);
    require(service.unsafeRegions() == 0 && !service.isUnsafe({0, 0, 0}),
        "Expired impacts permanently blocked checkpoint terrain");
    auto malformed = meteor;
    malformed.position.x = infinity;
    require(!service.emit(malformed), "Non-finite impact was accepted");
    require(!service.emit(meteorHazard({}, {0, 1, 0}, {}, nan, 7)),
        "Invalid meteor size was accepted");
    for (std::size_t i = 0; i < CharacterHazards::MaxPending; ++i)
    {
        auto item = meteor;
        item.id = i;
        require(service.emit(item), "Mailbox cannot hold a complete long-frame event burst");
    }
    require(!service.emit(meteor), "Mailbox capacity was not bounded");
    for (unsigned i = 0; i < 7; ++i)
        require(service.take(hit) && hit.id == i, "Mailbox head advanced incorrectly");
    for (unsigned i = 0; i < 7; ++i)
    {
        auto item = meteor; item.id = CharacterHazards::MaxPending + i;
        require(service.emit(item), "Ring did not reuse consumed slots");
    }
    for (std::size_t i = 7; i < CharacterHazards::MaxPending + 7; ++i)
        require(service.take(hit) && hit.id == i, "Mailbox wrapped in incorrect order");
    service.setEnabled(false);
    require(service.pending() == 0 && service.unsafeRegions() == 0 && !service.emit(meteor),
        "Scene retirement retained hits or exclusions");
}
}
int main()
{
    try { run(); std::cout << "PASS character hazards: sparse contacts, direct crush, outward/upward falloff, double precision, bounded mailbox and safe-checkpoint exclusions\n"; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
