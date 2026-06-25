// Quadtree.cpp — implementation (M3 / Step 3)
//
// Satisfies: O-FR-03
//
// Subdivision at depth k creates four children whose frames are the
// quadrant halves of the parent frame. Insertion is recursive: a
// non-leaf node forwards the entry to whichever child contains its
// AABB; if no child contains it fully, the entry stays at the current
// node. This keeps the index compact and queries fast.

#include "geometry/Quadtree.hpp"

#include <algorithm>

namespace aviation::geometry {

Quadtree::Quadtree(Bounds<double> frame) noexcept {
    root_        = new Node();
    root_->frame = frame;
    root_->isLeaf = true;
    root_->depth  = 0;
}

Quadtree::~Quadtree() noexcept { clear(); }

void Quadtree::clear() noexcept {
    clearNode(root_);
    root_ = nullptr;
    size_ = 0;
}

void Quadtree::reset(Bounds<double> frame) noexcept {
    clear();
    root_        = new Node();
    root_->frame = frame;
    root_->isLeaf = true;
    root_->depth  = 0;
}

void Quadtree::clearNode(Node* n) noexcept {
    if (n == nullptr) return;
    for (Node* c : n->children) clearNode(c);
    delete n;
}

void Quadtree::subdivide(Node* n) noexcept {
    const double midLat = (n->frame.minLat + n->frame.maxLat) * 0.5;
    const double midLon = (n->frame.minLon + n->frame.maxLon) * 0.5;
    // NW: high lat, low lon
    n->children[0] = new Node();
    n->children[0]->frame = {midLat, n->frame.maxLat, n->frame.minLon, midLon};
    // NE: high lat, high lon
    n->children[1] = new Node();
    n->children[1]->frame = {midLat, n->frame.maxLat, midLon, n->frame.maxLon};
    // SW: low lat, low lon
    n->children[2] = new Node();
    n->children[2]->frame = {n->frame.minLat, midLat, n->frame.minLon, midLon};
    // SE: low lat, high lon
    n->children[3] = new Node();
    n->children[3]->frame = {n->frame.minLat, midLat, midLon, n->frame.maxLon};
    for (Node* c : n->children) {
        c->isLeaf = true;
        c->depth  = n->depth + 1;
    }
    n->isLeaf = false;

    // Re-home existing entries.
    std::vector<Entry> keep;
    keep.reserve(n->entries.size());
    for (const Entry& e : n->entries) {
        bool placed = false;
        for (Node* c : n->children) {
            if (c->frame.contains(e.bounds)) {
                c->entries.push_back(e);
                placed = true;
                break;
            }
        }
        if (!placed) keep.push_back(e);
    }
    n->entries = std::move(keep);
}

bool Quadtree::insertInto(Node* n, const Entry& e) noexcept {
    if (n == nullptr) return false;
    if (n->isLeaf) {
        if (n->entries.size() < kLeafCapacity || n->depth >= kMaxDepth) {
            n->entries.push_back(e);
            return true;
        }
        subdivide(n);
        // fall through to attempt insertion into a child
    }
    for (Node* c : n->children) {
        if (c->frame.contains(e.bounds)) {
            return insertInto(c, e);
        }
    }
    // Doesn't fit any quadrant; keep at this level.
    n->entries.push_back(e);
    return true;
}

bool Quadtree::insert(Bounds<double> bounds, std::uint32_t id) noexcept {
    if (root_ == nullptr || !root_->frame.intersects(bounds)) return false;
    const Entry e{bounds, id};
    const bool ok = insertInto(root_, e);
    if (ok) ++size_;
    return ok;
}

void Quadtree::queryNode(const Node* n, const Bounds<double>& range,
                         std::vector<std::uint32_t>& out) const {
    if (n == nullptr || !n->frame.intersects(range)) return;
    for (const Entry& e : n->entries) {
        if (e.bounds.intersects(range)) out.push_back(e.id);
    }
    for (Node* c : n->children) queryNode(c, range, out);
}

void Quadtree::query(Bounds<double> range, std::vector<std::uint32_t>& out) const {
    out.clear();
    if (root_ != nullptr) queryNode(root_, range, out);
}

} // namespace aviation::geometry