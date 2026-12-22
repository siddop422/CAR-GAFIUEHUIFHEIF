#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace gaxlt {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;

    Vec2& operator+=(Vec2 other) noexcept;
    Vec2& operator-=(Vec2 other) noexcept;
    Vec2& operator*=(double scalar) noexcept;
};

Vec2 operator+(Vec2 a, Vec2 b) noexcept;
Vec2 operator-(Vec2 a, Vec2 b) noexcept;
Vec2 operator*(Vec2 value, double scalar) noexcept;
Vec2 operator/(Vec2 value, double scalar) noexcept;
double length(Vec2 value) noexcept;

struct Body {
    Vec2 position;
    Vec2 velocity;
    Vec2 acceleration;
    double mass = 1.0;
    double luminosity = 1.0;
    std::uint8_t color = 0;
    bool isCore = false;
};

struct Settings {
    std::size_t starCount = 1800;
    std::uint32_t seed = 0x6A09E667u;
    double gravitationalConstant = 0.72;
    double softening = 0.75;
    double openingAngle = 0.62;
    double galaxyRadius = 112.0;
};

struct Statistics {
    std::size_t starCount = 0;
    double age = 0.0;
    double meanRadius = 0.0;
    double meanSpeed = 0.0;
    double kineticEnergy = 0.0;
    double potentialEnergy = 0.0;
    double energyDriftPercent = 0.0;
    double totalMass = 0.0;
};

class Simulation {
public:
    explicit Simulation(Settings settings = {});

    void reset(Settings settings);
    void step(double dt);
    void addStars(std::size_t count);
    void addStarAt(Vec2 position);

    const std::vector<Body>& bodies() const noexcept;
    const Settings& settings() const noexcept;
    double age() const noexcept;
    Statistics statistics(bool includeEnergy = true) const;

private:
    struct Node {
        Vec2 center;
        Vec2 centerOfMass;
        double halfSize = 0.0;
        double mass = 0.0;
        int bodyHead = -1;
        int bodyCount = 0;
        int children[4] = {-1, -1, -1, -1};
        bool leaf = true;
    };

    Settings settings_;
    std::vector<Body> bodies_;
    std::vector<Node> nodes_;
    std::vector<int> nextBody_;
    double age_ = 0.0;
    double referenceEnergy_ = 0.0;
    std::uint64_t randomState_ = 1;

    std::uint32_t randomU32() noexcept;
    double randomUnit() noexcept;
    double randomNormal() noexcept;
    void rebuildTree();
    int makeChild(int parent, int quadrant);
    int childFor(int node, Vec2 point);
    void insertBody(int node, int body, int depth);
    void aggregate(int node);
    Vec2 accelerationAt(int node, int target, double softeningSquared, double openingAngleSquared) const;
    void applyAccelerations();
    void addRandomStar(double radiusBias = 0.0);
    double calculateEnergy() const;
};

} // namespace gaxlt
