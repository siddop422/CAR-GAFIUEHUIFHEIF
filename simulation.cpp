#include "simulation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace gaxlt {
namespace {

constexpr int kMaximumTreeDepth = 30;
constexpr int kLeafCapacity = 4;
constexpr double kMinimumCellSize = 1.0e-8;
constexpr double kTwoPi = 2.0 * std::numbers::pi;

double squaredLength(Vec2 value) noexcept {
    return value.x * value.x + value.y * value.y;
}

int quadrantFor(Vec2 point, Vec2 center) noexcept {
    return (point.x >= center.x ? 1 : 0) | (point.y >= center.y ? 2 : 0);
}

} // namespace

Vec2& Vec2::operator+=(Vec2 other) noexcept {
    x += other.x;
    y += other.y;
    return *this;
}

Vec2& Vec2::operator-=(Vec2 other) noexcept {
    x -= other.x;
    y -= other.y;
    return *this;
}

Vec2& Vec2::operator*=(double scalar) noexcept {
    x *= scalar;
    y *= scalar;
    return *this;
}

Vec2 operator+(Vec2 a, Vec2 b) noexcept {
    return a += b;
}

Vec2 operator-(Vec2 a, Vec2 b) noexcept {
    return a -= b;
}

Vec2 operator*(Vec2 value, double scalar) noexcept {
    return value *= scalar;
}

Vec2 operator/(Vec2 value, double scalar) noexcept {
    return value * (1.0 / scalar);
}

double length(Vec2 value) noexcept {
    return std::sqrt(squaredLength(value));
}

Simulation::Simulation(Settings settings) {
    reset(settings);
}

void Simulation::reset(Settings settings) {
    if (settings.starCount < 1 || settings.starCount > 12000) {
        throw std::invalid_argument("starCount must be between 1 and 12000");
    }
    if (!std::isfinite(settings.gravitationalConstant) ||
        !std::isfinite(settings.softening) ||
        !std::isfinite(settings.openingAngle) ||
        !std::isfinite(settings.galaxyRadius) ||
        !(settings.gravitationalConstant > 0.0) ||
        !(settings.softening > 0.0) ||
        !(settings.openingAngle > 0.0 && settings.openingAngle <= 2.0) ||
        !(settings.galaxyRadius > 0.0)) {
        throw std::invalid_argument("simulation constants must be positive");
    }

    settings_ = settings;
    randomState_ = settings.seed == 0 ? 1u : settings.seed;
    age_ = 0.0;
    bodies_.clear();
    bodies_.reserve(settings.starCount + 1);

    Body core;
    core.mass = std::max(90.0, static_cast<double>(settings.starCount) * 0.16);
    core.luminosity = 1.0;
    core.color = 4;
    core.isCore = true;
    bodies_.push_back(core);

    for (std::size_t i = 0; i < settings.starCount; ++i) {
        addRandomStar();
    }

    // Put the galaxy in its barycentric frame so it does not drift because of
    // random sampling noise in the initial disk.
    Vec2 centerOfMass{};
    Vec2 meanVelocity{};
    double totalMass = 0.0;
    for (const Body& body : bodies_) {
        centerOfMass += body.position * body.mass;
        meanVelocity += body.velocity * body.mass;
        totalMass += body.mass;
    }
    centerOfMass = centerOfMass / totalMass;
    meanVelocity = meanVelocity / totalMass;
    for (Body& body : bodies_) {
        body.position -= centerOfMass;
        body.velocity -= meanVelocity;
    }

    applyAccelerations();
    referenceEnergy_ = calculateEnergy();
}

void Simulation::step(double dt) {
    if (!(dt > 0.0) || !std::isfinite(dt)) {
        return;
    }

    // Kick-drift-kick (leapfrog) is time-reversible and much more stable for
    // orbital motion than a first-order Euler update. Acceleration at the
    // current positions is cached from reset/the previous step, so only the
    // new-position force pass is needed here.
    const double halfDt = dt * 0.5;
    for (Body& body : bodies_) {
        body.velocity += body.acceleration * halfDt;
        body.position += body.velocity * dt;
    }
    applyAccelerations();
    for (Body& body : bodies_) {
        body.velocity += body.acceleration * halfDt;
    }
    age_ += dt;
}

void Simulation::addStars(std::size_t count) {
    if (count == 0) {
        return;
    }
    const std::size_t currentStars = bodies_.size() - 1;
    count = std::min(count, 12000 - currentStars);
    if (count == 0) {
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        addRandomStar(0.12);
    }
    applyAccelerations();
    referenceEnergy_ = calculateEnergy();
}

void Simulation::addStarAt(Vec2 position) {
    if (bodies_.size() >= 12001 || !std::isfinite(position.x) ||
        !std::isfinite(position.y) || std::abs(position.x) > 100000.0 ||
        std::abs(position.y) > 100000.0) {
        return;
    }
    const Vec2 radial = position - bodies_.front().position;
    const double radius = std::max(2.0, length(radial));
    const double diskScale = settings_.galaxyRadius * 0.25;
    const double enclosedFraction =
        1.0 - (1.0 + radius / diskScale) * std::exp(-radius / diskScale);
    const double enclosedMass = bodies_.front().mass +
        static_cast<double>(bodies_.size() - 1) * enclosedFraction * 0.72;
    const double orbitalSpeed = std::sqrt(
        settings_.gravitationalConstant * enclosedMass /
        std::sqrt(radius * radius + settings_.softening * settings_.softening));

    Body body;
    body.position = position;
    body.velocity = { -radial.y / radius * orbitalSpeed,
                       radial.x / radius * orbitalSpeed };
    body.mass = 0.75 + randomUnit() * 0.5;
    body.luminosity = 0.55 + randomUnit() * 1.6;
    body.color = static_cast<std::uint8_t>(randomU32() % 4u);
    bodies_.push_back(body);
    applyAccelerations();
    referenceEnergy_ = calculateEnergy();
}

const std::vector<Body>& Simulation::bodies() const noexcept {
    return bodies_;
}

const Settings& Simulation::settings() const noexcept {
    return settings_;
}

double Simulation::age() const noexcept {
    return age_;
}

Statistics Simulation::statistics(bool includeEnergy) const {
    Statistics result;
    result.starCount = bodies_.empty() ? 0 : bodies_.size() - 1;
    result.age = age_;

    if (bodies_.empty()) {
        return result;
    }

    double radiusSum = 0.0;
    double speedSum = 0.0;
    for (const Body& body : bodies_) {
        result.totalMass += body.mass;
        result.kineticEnergy += 0.5 * body.mass * squaredLength(body.velocity);
        if (!body.isCore) {
            radiusSum += length(body.position - bodies_.front().position);
            speedSum += length(body.velocity);
        }
    }

    if (result.starCount != 0) {
        result.meanRadius = radiusSum / static_cast<double>(result.starCount);
        result.meanSpeed = speedSum / static_cast<double>(result.starCount);
    }
    if (includeEnergy) {
        result.potentialEnergy = calculateEnergy() - result.kineticEnergy;
        const double totalEnergy = result.kineticEnergy + result.potentialEnergy;
        if (std::abs(referenceEnergy_) > 1.0e-12) {
            result.energyDriftPercent =
                100.0 * (totalEnergy - referenceEnergy_) / std::abs(referenceEnergy_);
        }
    }
    return result;
}

std::uint32_t Simulation::randomU32() noexcept {
    // PCG-XSH-RR: deterministic and independent of the platform STL.
    const std::uint64_t oldState = randomState_;
    randomState_ = oldState * 6364136223846793005ULL +
                   1442695040888963407ULL;
    const std::uint32_t word = static_cast<std::uint32_t>(
        ((oldState >> 18u) ^ oldState) >> 27u);
    const std::uint32_t rotation = static_cast<std::uint32_t>(oldState >> 59u);
    return (word >> rotation) | (word << ((-rotation) & 31u));
}

double Simulation::randomUnit() noexcept {
    return (static_cast<double>(randomU32()) + 0.5) / 4294967296.0;
}

double Simulation::randomNormal() noexcept {
    const double u1 = std::max(randomUnit(), 1.0e-12);
    const double u2 = randomUnit();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(kTwoPi * u2);
}

void Simulation::addRandomStar(double radiusBias) {
    // Exponential disk, wound into two subtle logarithmic arms.
    const double diskScale = settings_.galaxyRadius * 0.25;
    const double u1 = std::max(randomUnit(), 1.0e-12);
    const double u2 = std::max(randomUnit(), 1.0e-12);
    const double radius = std::max(
        3.0, -diskScale * (std::log(u1) + std::log(u2)) + radiusBias);
    const double arm = (randomU32() & 1u) == 0u ? 0.0 : std::numbers::pi;
    const double angle = arm +
        0.48 * std::log(std::max(0.18, radius / 18.0)) +
        randomNormal() * 0.24;
    const Vec2 radial{std::cos(angle), std::sin(angle)};
    const Vec2 tangent{-radial.y, radial.x};

    const double enclosedFraction =
        1.0 - (1.0 + radius / diskScale) * std::exp(-radius / diskScale);
    const double starMass = 0.72 + randomUnit() * 0.56;
    const double enclosedMass = bodies_.front().mass +
        static_cast<double>(settings_.starCount) * enclosedFraction * 0.72;
    const double softenedRadius =
        std::sqrt(radius * radius + settings_.softening * settings_.softening);
    const double circularSpeed = std::sqrt(
        settings_.gravitationalConstant * enclosedMass / softenedRadius);

    Body body;
    body.position = radial * radius;
    body.velocity = tangent * circularSpeed +
        radial * (randomNormal() * circularSpeed * 0.025) +
        tangent * (randomNormal() * circularSpeed * 0.035);
    body.mass = starMass;
    body.luminosity = 0.45 + std::pow(randomUnit(), 2.2) * 2.5;
    body.color = static_cast<std::uint8_t>(randomU32() % 4u);
    bodies_.push_back(body);
}

void Simulation::rebuildTree() {
    nodes_.clear();
    nextBody_.assign(bodies_.size(), -1);
    nodes_.reserve(bodies_.size() * 2 + 8);

    double minX = std::numeric_limits<double>::max();
    double minY = std::numeric_limits<double>::max();
    double maxX = std::numeric_limits<double>::lowest();
    double maxY = std::numeric_limits<double>::lowest();
    for (const Body& body : bodies_) {
        minX = std::min(minX, body.position.x);
        minY = std::min(minY, body.position.y);
        maxX = std::max(maxX, body.position.x);
        maxY = std::max(maxY, body.position.y);
    }

    const Vec2 center{(minX + maxX) * 0.5, (minY + maxY) * 0.5};
    const double halfSize =
        std::max({(maxX - minX) * 0.5, (maxY - minY) * 0.5, 1.0}) * 1.001;
    Node root;
    root.center = center;
    root.halfSize = halfSize;
    nodes_.push_back(root);

    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        insertBody(0, static_cast<int>(i), 0);
    }
    aggregate(0);
}

int Simulation::makeChild(int parent, int quadrant) {
    const Node& source = nodes_[static_cast<std::size_t>(parent)];
    const double childHalf = source.halfSize * 0.5;
    const Vec2 offset{
        (quadrant & 1) != 0 ? childHalf : -childHalf,
        (quadrant & 2) != 0 ? childHalf : -childHalf
    };
    Node child;
    child.center = source.center + offset;
    child.halfSize = childHalf;
    const int childIndex = static_cast<int>(nodes_.size());
    nodes_.push_back(child);
    nodes_[static_cast<std::size_t>(parent)].children[quadrant] = childIndex;
    return childIndex;
}

int Simulation::childFor(int node, Vec2 point) {
    const int quadrant = quadrantFor(point, nodes_[static_cast<std::size_t>(node)].center);
    int child = nodes_[static_cast<std::size_t>(node)].children[quadrant];
    if (child < 0) {
        child = makeChild(node, quadrant);
    }
    return child;
}

void Simulation::insertBody(int nodeIndex, int bodyIndex, int depth) {
    const std::size_t nodeOffset = static_cast<std::size_t>(nodeIndex);
    if (nodes_[nodeOffset].leaf) {
        if (nodes_[nodeOffset].bodyHead < 0) {
            nodes_[nodeOffset].bodyHead = bodyIndex;
            nodes_[nodeOffset].bodyCount = 1;
            return;
        }

        // Keep a small bucket at each leaf. This reduces tree depth and node
        // traversal overhead while still evaluating nearby particles exactly.
        if (depth >= kMaximumTreeDepth ||
            nodes_[nodeOffset].halfSize < kMinimumCellSize) {
            nextBody_[static_cast<std::size_t>(bodyIndex)] =
                nodes_[nodeOffset].bodyHead;
            nodes_[nodeOffset].bodyHead = bodyIndex;
            ++nodes_[nodeOffset].bodyCount;
            return;
        }

        if (nodes_[nodeOffset].bodyCount >= kLeafCapacity) {
            // Reinsert every particle already in this bucket before placing
            // the new one. Capturing next first keeps the linked list intact.
            int existing = nodes_[nodeOffset].bodyHead;
            nodes_[nodeOffset].bodyHead = -1;
            nodes_[nodeOffset].bodyCount = 0;
            nodes_[nodeOffset].leaf = false;
            while (existing >= 0) {
                const int next = nextBody_[static_cast<std::size_t>(existing)];
                nextBody_[static_cast<std::size_t>(existing)] = -1;
                const int child = childFor(
                    nodeIndex, bodies_[static_cast<std::size_t>(existing)].position);
                insertBody(child, existing, depth + 1);
                existing = next;
            }
        } else {
            nextBody_[static_cast<std::size_t>(bodyIndex)] =
                nodes_[nodeOffset].bodyHead;
            nodes_[nodeOffset].bodyHead = bodyIndex;
            ++nodes_[nodeOffset].bodyCount;
            return;
        }
    }

    const int child = childFor(
        nodeIndex, bodies_[static_cast<std::size_t>(bodyIndex)].position);
    insertBody(child, bodyIndex, depth + 1);
}

void Simulation::aggregate(int nodeIndex) {
    Node& node = nodes_[static_cast<std::size_t>(nodeIndex)];
    node.mass = 0.0;
    node.centerOfMass = {};

    if (node.leaf) {
        for (int body = node.bodyHead; body >= 0;
             body = nextBody_[static_cast<std::size_t>(body)]) {
            const Body& source = bodies_[static_cast<std::size_t>(body)];
            node.mass += source.mass;
            node.centerOfMass += source.position * source.mass;
        }
    } else {
        for (const int child : node.children) {
            if (child < 0) {
                continue;
            }
            aggregate(child);
            const Node& source = nodes_[static_cast<std::size_t>(child)];
            node.mass += source.mass;
            node.centerOfMass += source.centerOfMass * source.mass;
        }
    }

    if (node.mass > 0.0) {
        node.centerOfMass = node.centerOfMass / node.mass;
    }
}

Vec2 Simulation::accelerationAt(int nodeIndex, int targetIndex,
                                           double softeningSquared,
                                           double openingAngleSquared) const {
    Vec2 acceleration{};
    if (nodeIndex < 0) {
        return acceleration;
    }

    const Body& target = bodies_[static_cast<std::size_t>(targetIndex)];
    const Node& node = nodes_[static_cast<std::size_t>(nodeIndex)];
    if (node.mass <= 0.0) {
        return acceleration;
    }

    const double gravity = settings_.gravitationalConstant;
    if (node.leaf) {
        for (int body = node.bodyHead; body >= 0;
             body = nextBody_[static_cast<std::size_t>(body)]) {
            if (body == targetIndex) {
                continue;
            }
            const Body& source = bodies_[static_cast<std::size_t>(body)];
            const double dx = source.position.x - target.position.x;
            const double dy = source.position.y - target.position.y;
            const double distanceSquared =
                dx * dx + dy * dy + softeningSquared;
            const double inverseDistance = 1.0 / std::sqrt(distanceSquared);
            const double scale = gravity * source.mass *
                                 inverseDistance / distanceSquared;
            acceleration.x += dx * scale;
            acceleration.y += dy * scale;
        }
        return acceleration;
    }

    const double dx = node.centerOfMass.x - target.position.x;
    const double dy = node.centerOfMass.y - target.position.y;
    const double distanceSquared = dx * dx + dy * dy + softeningSquared;
    const double cellSize = node.halfSize * 2.0;
    const bool containsTarget =
        std::abs(target.position.x - node.center.x) <= node.halfSize &&
        std::abs(target.position.y - node.center.y) <= node.halfSize;

    // Squared Barnes-Hut acceptance avoids a square root and division for
    // nodes that must be opened. The accepted path reuses one inverse sqrt.
    if (!containsTarget && distanceSquared > 0.0 &&
        cellSize * cellSize < openingAngleSquared * distanceSquared) {
        const double inverseDistance = 1.0 / std::sqrt(distanceSquared);
        const double scale = gravity * node.mass *
                             inverseDistance / distanceSquared;
        acceleration.x = dx * scale;
        acceleration.y = dy * scale;
        return acceleration;
    }

    for (const int child : node.children) {
        if (child >= 0) {
            acceleration += accelerationAt(child, targetIndex,
                                           softeningSquared,
                                           openingAngleSquared);
        }
    }
    return acceleration;
}

void Simulation::applyAccelerations() {
    rebuildTree();
    const double softeningSquared = settings_.softening * settings_.softening;
    const double openingAngleSquared =
        settings_.openingAngle * settings_.openingAngle;
    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        bodies_[i].acceleration = accelerationAt(
            0, static_cast<int>(i), softeningSquared, openingAngleSquared);
    }
}

double Simulation::calculateEnergy() const {
    if (bodies_.empty() || nodes_.empty()) {
        return 0.0;
    }

    double kinetic = 0.0;
    double potential = 0.0;
    const double softeningSquared = settings_.softening * settings_.softening;

    for (std::size_t i = 0; i < bodies_.size(); ++i) {
        const Body& target = bodies_[i];
        kinetic += 0.5 * target.mass * squaredLength(target.velocity);
        const auto visit = [&](auto&& self, int nodeIndex) -> double {
            const Node& node = nodes_[static_cast<std::size_t>(nodeIndex)];
            if (node.mass <= 0.0) {
                return 0.0;
            }
            if (node.leaf) {
                double sum = 0.0;
                for (int sourceIndex = node.bodyHead; sourceIndex >= 0;
                     sourceIndex =
                         nextBody_[static_cast<std::size_t>(sourceIndex)]) {
                    if (sourceIndex == static_cast<int>(i)) {
                        continue;
                    }
                    const Body& source =
                        bodies_[static_cast<std::size_t>(sourceIndex)];
                    const Vec2 delta = source.position - target.position;
                    sum -= settings_.gravitationalConstant * target.mass *
                        source.mass /
                        std::sqrt(squaredLength(delta) + softeningSquared);
                }
                return sum;
            }

            const Vec2 delta = node.centerOfMass - target.position;
            const double distanceSquared =
                squaredLength(delta) + softeningSquared;
            const bool containsTarget =
                std::abs(target.position.x - node.center.x) <= node.halfSize &&
                std::abs(target.position.y - node.center.y) <= node.halfSize;
            const double cellSize = node.halfSize * 2.0;
            if (!containsTarget && distanceSquared > 0.0 &&
                cellSize * cellSize <
                    settings_.openingAngle * settings_.openingAngle *
                    distanceSquared) {
                return -settings_.gravitationalConstant * target.mass * node.mass /
                       std::sqrt(distanceSquared);
            }

            double sum = 0.0;
            for (const int child : node.children) {
                if (child >= 0) {
                    sum += self(self, child);
                }
            }
            return sum;
        };
        potential += visit(visit, 0);
    }

    return kinetic + potential * 0.5;
}

} // namespace gaxlt
