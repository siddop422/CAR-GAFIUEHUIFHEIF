#include "simulation.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool finite(gaxlt::Vec2 value) {
    return std::isfinite(value.x) && std::isfinite(value.y);
}

void testDeterministicInitialization() {
    gaxlt::Settings settings;
    settings.starCount = 96;
    settings.seed = 0x12345678u;
    const gaxlt::Simulation first(settings);
    const gaxlt::Simulation second(settings);

    require(first.bodies().size() == 97, "initial star count is incorrect");
    for (std::size_t i = 0; i < first.bodies().size(); ++i) {
        const auto& a = first.bodies()[i];
        const auto& b = second.bodies()[i];
        require(a.position.x == b.position.x &&
                    a.position.y == b.position.y &&
                    a.velocity.x == b.velocity.x &&
                    a.velocity.y == b.velocity.y,
                "same seed did not produce the same galaxy");
    }
}

void testStableIntegrationAndMass() {
    gaxlt::Settings settings;
    settings.starCount = 128;
    settings.seed = 17;
    gaxlt::Simulation simulation(settings);
    const double initialMass = simulation.statistics().totalMass;

    for (int i = 0; i < 240; ++i) {
        simulation.step(1.0 / 120.0);
    }

    const auto stats = simulation.statistics();
    require(stats.starCount == settings.starCount,
            "particle count changed during integration");
    require(std::abs(stats.totalMass - initialMass) < 1.0e-9,
            "mass was not conserved");
    require(std::isfinite(stats.age) && std::isfinite(stats.meanRadius) &&
                std::isfinite(stats.meanSpeed) &&
                std::isfinite(stats.energyDriftPercent),
            "simulation produced non-finite statistics");
    for (const auto& body : simulation.bodies()) {
        require(finite(body.position) && finite(body.velocity) &&
                    finite(body.acceleration),
                "simulation produced a non-finite body");
    }
}

void testParticleControls() {
    gaxlt::Settings settings;
    settings.starCount = 32;
    settings.seed = 5;
    gaxlt::Simulation simulation(settings);

    simulation.addStars(16);
    require(simulation.bodies().size() == 49,
            "adding a star cluster did not update the population");
    simulation.addStarAt({4.0, -3.0});
    require(simulation.bodies().size() == 50,
            "placing a star did not update the population");

    simulation.step(1.0 / 120.0);
    const auto stats = simulation.statistics();
    require(stats.starCount == 49, "reported particle count is incorrect");
    require(std::isfinite(stats.energyDriftPercent),
            "energy diagnostic became non-finite after adding stars");
}

void testExactBarnesHutForceMode() {
    gaxlt::Settings settings;
    settings.starCount = 48;
    settings.seed = 0xABCDEFu;
    settings.openingAngle = 0.0001;
    gaxlt::Simulation simulation(settings);

    const auto& bodies = simulation.bodies();
    const double softeningSquared = settings.softening * settings.softening;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        gaxlt::Vec2 expected{};
        for (std::size_t j = 0; j < bodies.size(); ++j) {
            if (i == j) {
                continue;
            }
            const double dx = bodies[j].position.x - bodies[i].position.x;
            const double dy = bodies[j].position.y - bodies[i].position.y;
            const double distanceSquared =
                dx * dx + dy * dy + softeningSquared;
            const double inverseDistance = 1.0 / std::sqrt(distanceSquared);
            const double scale = settings.gravitationalConstant *
                bodies[j].mass * inverseDistance / distanceSquared;
            expected.x += dx * scale;
            expected.y += dy * scale;
        }

        const auto actual = bodies[i].acceleration;
        const double error = std::hypot(actual.x - expected.x,
                                        actual.y - expected.y);
        require(error < 1.0e-10,
                "small opening angle did not match direct gravity");
    }
}

void testInputValidation() {
    gaxlt::Settings settings;
    settings.starCount = 0;
    bool rejectedInvalidSettings = false;
    try {
        gaxlt::Simulation invalid(settings);
    } catch (const std::invalid_argument&) {
        rejectedInvalidSettings = true;
    }
    require(rejectedInvalidSettings, "invalid star count was accepted");

    settings.starCount = 8;
    gaxlt::Simulation simulation(settings);
    const std::size_t before = simulation.bodies().size();
    simulation.addStarAt({std::numeric_limits<double>::quiet_NaN(), 0.0});
    simulation.step(std::numeric_limits<double>::quiet_NaN());
    require(simulation.bodies().size() == before,
            "invalid placement changed the particle count");
    require(simulation.age() == 0.0, "invalid time step changed system age");
}

} // namespace

int main() {
    try {
        testDeterministicInitialization();
        testStableIntegrationAndMass();
        testParticleControls();
        testExactBarnesHutForceMode();
        testInputValidation();
        std::cout << "GAXLT simulation tests passed (5 suites).\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << "GAXLT simulation tests failed: " << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
