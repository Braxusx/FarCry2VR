#pragma once
#include "reader.h"
#include <cmath>

namespace fc2::assets {
using Point = std::array<double, 3>;
using Quat = std::array<double, 4>; // x, y, z, w
struct Matrix {
    double v[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    double* operator[](size_t i) { return v[i]; }
    const double* operator[](size_t i) const { return v[i]; }
};
Matrix operator*(const Matrix& a, const Matrix& b);
Matrix Inverse(const Matrix& a); // rigid row-vector transform
Matrix Transform(Quat q, Point p);
Point TransformPoint(Point p, const Matrix& m);
Matrix Axes(double x, double y, double z);
struct Bone {
    std::string name;
    int parent;
    Quat rotation;
    Point pos;
};
using Rig = std::vector<Bone>;
Rig ReadRig(const Bytes& data);
std::vector<std::string> ReadAnimationOrder(const Bytes& data);

struct Tracks {
    const Bytes* data;
    std::map<size_t, std::map<int, Quat>> rotations;
    std::map<size_t, Point> positions;
    std::map<size_t, size_t> moving;
    int count, frames;
    Tracks(const Bytes& data, size_t mask, size_t sections);
    Quat Rotation(size_t bone, int frame, Quat fallback) const;
    Point Position(size_t bone, int frame, Point fallback, bool animated) const;
};

struct Clip {
    const Bytes& data;
    Tracks body;
    std::vector<std::pair<std::string, std::string>> elements;
    std::vector<Tracks> scene;
    explicit Clip(const Bytes& data);
};

struct Pose {
    const Clip& clip;
    int frame;
    std::map<std::string, Matrix> body, handLocal;
    Pose(const Rig& character, const std::vector<std::string>& order, const Clip& clip, int frame);
    std::vector<Matrix> Fingers(char side = 'L') const;
    Matrix Wrist() const;
    std::vector<Matrix> Parts(const Rig& rig, size_t block = 0, int at = -1, bool belt = false) const;
    Matrix InHand(const Matrix& part, size_t block = 0) const;
};
std::pair<Matrix, std::map<std::string, Matrix>> RatchetBasis(const Rig& rig);
} // namespace fc2::assets
