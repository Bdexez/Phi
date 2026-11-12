#include <phi/scene/Bvh.hpp>

#include <phi/core/Assert.hpp>

#include <queue>

namespace phi::scene {

i32 DynamicBvh::allocateNode() {
    if (freeList_ != kInvalidProxy) {
        const i32 index = freeList_;
        Node& node = nodes_[static_cast<usize>(index)];
        freeList_ = node.parent;
        node.parent = kInvalidProxy;
        node.left = kInvalidProxy;
        node.right = kInvalidProxy;
        node.height = 0;
        node.entity = {};
        return index;
    }
    const i32 index = static_cast<i32>(nodes_.size());
    Node node;
    node.height = 0;
    nodes_.push_back(node);
    return index;
}

void DynamicBvh::freeNode(i32 index) {
    Node& node = nodes_[static_cast<usize>(index)];
    node.parent = freeList_;
    node.left = kInvalidProxy;
    node.right = kInvalidProxy;
    node.height = -1;
    node.entity = {};
    freeList_ = index;
}

DynamicBvh::ProxyId DynamicBvh::insert(ecs::Entity entity, const Aabb& bounds) {
    const i32 leaf = allocateNode();
    nodes_[static_cast<usize>(leaf)].bounds = bounds.expanded(fatMargin_);
    nodes_[static_cast<usize>(leaf)].entity = entity;
    nodes_[static_cast<usize>(leaf)].height = 0;
    insertLeaf(leaf);
    ++leafCount_;
    return leaf;
}

void DynamicBvh::remove(ProxyId proxy) {
    PHI_ASSERT(proxy >= 0 && static_cast<usize>(proxy) < nodes_.size(), "invalid BVH proxy");
    PHI_ASSERT(nodes_[static_cast<usize>(proxy)].isLeaf(), "BVH remove on non-leaf");
    removeLeaf(proxy);
    freeNode(proxy);
    --leafCount_;
}

bool DynamicBvh::update(ProxyId proxy, const Aabb& bounds) {
    PHI_ASSERT(proxy >= 0 && static_cast<usize>(proxy) < nodes_.size(), "invalid BVH proxy");
    Node& node = nodes_[static_cast<usize>(proxy)];
    PHI_ASSERT(node.isLeaf(), "BVH update on non-leaf");

    // Fast path: still fits inside the fat AABB -> no tree restructuring needed!
    if (node.bounds.contains(bounds)) {
        const Aabb huge = bounds.expanded(fatMargin_ * 4.0f);
        if (huge.contains(node.bounds)) {
            return false;
        }
    }

    removeLeaf(proxy);
    nodes_[static_cast<usize>(proxy)].bounds = bounds.expanded(fatMargin_);
    insertLeaf(proxy);
    return true;
}

void DynamicBvh::clear() {
    nodes_.clear();
    root_ = kInvalidProxy;
    freeList_ = kInvalidProxy;
    leafCount_ = 0;
}

ecs::Entity DynamicBvh::entityOf(ProxyId proxy) const {
    PHI_ASSERT(proxy >= 0 && static_cast<usize>(proxy) < nodes_.size(), "invalid BVH proxy");
    return nodes_[static_cast<usize>(proxy)].entity;
}

const Aabb& DynamicBvh::fatBounds(ProxyId proxy) const {
    PHI_ASSERT(proxy >= 0 && static_cast<usize>(proxy) < nodes_.size(), "invalid BVH proxy");
    return nodes_[static_cast<usize>(proxy)].bounds;
}

i32 DynamicBvh::findBestSibling(const Aabb& leafBounds) const {
    // Surface Area Heuristic (SAH) branch-and-bound search (Erin Catto).
    const f32 leafArea = leafBounds.surfaceArea();
    i32 bestSibling = root_;
    f32 bestCost = Aabb::merged(nodes_[static_cast<usize>(root_)].bounds, leafBounds).surfaceArea();

    struct Candidate {
        i32 index;
        f32 inheritedCost;
        bool operator>(const Candidate& other) const { return inheritedCost > other.inheritedCost; }
    };
    std::priority_queue<Candidate, std::vector<Candidate>, std::greater<>> pq;
    pq.push({root_, 0.0f});

    while (!pq.empty()) {
        const Candidate cur = pq.top();
        pq.pop();
        if (cur.inheritedCost + leafArea >= bestCost) {
            break;  // lower bound cannot beat bestCost
        }

        const Node& node = nodes_[static_cast<usize>(cur.index)];
        const f32 directCost = Aabb::merged(node.bounds, leafBounds).surfaceArea();
        const f32 totalCost = directCost + cur.inheritedCost;
        if (totalCost < bestCost) {
            bestCost = totalCost;
            bestSibling = cur.index;
        }

        if (!node.isLeaf()) {
            const f32 childInherited = cur.inheritedCost + (directCost - node.bounds.surfaceArea());
            if (childInherited + leafArea < bestCost) {
                pq.push({node.left, childInherited});
                pq.push({node.right, childInherited});
            }
        }
    }
    return bestSibling;
}

void DynamicBvh::insertLeaf(i32 leaf) {
    if (root_ == kInvalidProxy) {
        root_ = leaf;
        nodes_[static_cast<usize>(root_)].parent = kInvalidProxy;
        return;
    }

    const Aabb leafBounds = nodes_[static_cast<usize>(leaf)].bounds;
    const i32 sibling = findBestSibling(leafBounds);
    const i32 oldParent = nodes_[static_cast<usize>(sibling)].parent;
    const i32 newParent = allocateNode();

    nodes_[static_cast<usize>(newParent)].parent = oldParent;
    nodes_[static_cast<usize>(newParent)].bounds = Aabb::merged(leafBounds, nodes_[static_cast<usize>(sibling)].bounds);
    nodes_[static_cast<usize>(newParent)].height = nodes_[static_cast<usize>(sibling)].height + 1;

    if (oldParent != kInvalidProxy) {
        if (nodes_[static_cast<usize>(oldParent)].left == sibling) {
            nodes_[static_cast<usize>(oldParent)].left = newParent;
        } else {
            nodes_[static_cast<usize>(oldParent)].right = newParent;
        }
    } else {
        root_ = newParent;
    }

    nodes_[static_cast<usize>(newParent)].left = sibling;
    nodes_[static_cast<usize>(newParent)].right = leaf;
    nodes_[static_cast<usize>(sibling)].parent = newParent;
    nodes_[static_cast<usize>(leaf)].parent = newParent;

    // Walk back up fixing heights, bounds, and AVL balance.
    i32 idx = nodes_[static_cast<usize>(leaf)].parent;
    while (idx != kInvalidProxy) {
        idx = balance(idx);
        const i32 left = nodes_[static_cast<usize>(idx)].left;
        const i32 right = nodes_[static_cast<usize>(idx)].right;
        nodes_[static_cast<usize>(idx)].height =
            1 + std::max(nodes_[static_cast<usize>(left)].height, nodes_[static_cast<usize>(right)].height);
        nodes_[static_cast<usize>(idx)].bounds =
            Aabb::merged(nodes_[static_cast<usize>(left)].bounds, nodes_[static_cast<usize>(right)].bounds);
        idx = nodes_[static_cast<usize>(idx)].parent;
    }
}

void DynamicBvh::removeLeaf(i32 leaf) {
    if (leaf == root_) {
        root_ = kInvalidProxy;
        return;
    }

    const i32 parent = nodes_[static_cast<usize>(leaf)].parent;
    const i32 grandParent = nodes_[static_cast<usize>(parent)].parent;
    const i32 sibling = nodes_[static_cast<usize>(parent)].left == leaf
                            ? nodes_[static_cast<usize>(parent)].right
                            : nodes_[static_cast<usize>(parent)].left;

    if (grandParent != kInvalidProxy) {
        if (nodes_[static_cast<usize>(grandParent)].left == parent) {
            nodes_[static_cast<usize>(grandParent)].left = sibling;
        } else {
            nodes_[static_cast<usize>(grandParent)].right = sibling;
        }
        nodes_[static_cast<usize>(sibling)].parent = grandParent;
        freeNode(parent);

        i32 idx = grandParent;
        while (idx != kInvalidProxy) {
            idx = balance(idx);
            const i32 left = nodes_[static_cast<usize>(idx)].left;
            const i32 right = nodes_[static_cast<usize>(idx)].right;
            nodes_[static_cast<usize>(idx)].bounds =
                Aabb::merged(nodes_[static_cast<usize>(left)].bounds, nodes_[static_cast<usize>(right)].bounds);
            nodes_[static_cast<usize>(idx)].height =
                1 + std::max(nodes_[static_cast<usize>(left)].height, nodes_[static_cast<usize>(right)].height);
            idx = nodes_[static_cast<usize>(idx)].parent;
        }
    } else {
        root_ = sibling;
        nodes_[static_cast<usize>(sibling)].parent = kInvalidProxy;
        freeNode(parent);
    }
}

i32 DynamicBvh::balance(i32 iA) {
    Node& a = nodes_[static_cast<usize>(iA)];
    if (a.isLeaf() || a.height < 2) {
        return iA;
    }

    const i32 iB = a.left;
    const i32 iC = a.right;
    Node& b = nodes_[static_cast<usize>(iB)];
    Node& c = nodes_[static_cast<usize>(iC)];
    const i32 diff = c.height - b.height;

    // Rotate C up.
    if (diff > 1) {
        const i32 iF = c.left;
        const i32 iG = c.right;
        Node& f = nodes_[static_cast<usize>(iF)];
        Node& g = nodes_[static_cast<usize>(iG)];

        c.left = iA;
        c.parent = a.parent;
        a.parent = iC;
        if (c.parent != kInvalidProxy) {
            if (nodes_[static_cast<usize>(c.parent)].left == iA) {
                nodes_[static_cast<usize>(c.parent)].left = iC;
            } else {
                nodes_[static_cast<usize>(c.parent)].right = iC;
            }
        } else {
            root_ = iC;
        }

        if (f.height > g.height) {
            c.right = iF;
            a.right = iG;
            g.parent = iA;
            a.bounds = Aabb::merged(b.bounds, g.bounds);
            c.bounds = Aabb::merged(a.bounds, f.bounds);
            a.height = 1 + std::max(b.height, g.height);
            c.height = 1 + std::max(a.height, f.height);
        } else {
            c.right = iG;
            a.right = iF;
            f.parent = iA;
            a.bounds = Aabb::merged(b.bounds, f.bounds);
            c.bounds = Aabb::merged(a.bounds, g.bounds);
            a.height = 1 + std::max(b.height, f.height);
            c.height = 1 + std::max(a.height, g.height);
        }
        return iC;
    }

    // Rotate B up.
    if (diff < -1) {
        const i32 iD = b.left;
        const i32 iE = b.right;
        Node& d = nodes_[static_cast<usize>(iD)];
        Node& e = nodes_[static_cast<usize>(iE)];

        b.left = iA;
        b.parent = a.parent;
        a.parent = iB;
        if (b.parent != kInvalidProxy) {
            if (nodes_[static_cast<usize>(b.parent)].left == iA) {
                nodes_[static_cast<usize>(b.parent)].left = iB;
            } else {
                nodes_[static_cast<usize>(b.parent)].right = iB;
            }
        } else {
            root_ = iB;
        }

        if (d.height > e.height) {
            b.right = iD;
            a.left = iE;
            e.parent = iA;
            a.bounds = Aabb::merged(c.bounds, e.bounds);
            b.bounds = Aabb::merged(a.bounds, d.bounds);
            a.height = 1 + std::max(c.height, e.height);
            b.height = 1 + std::max(a.height, d.height);
        } else {
            b.right = iE;
            a.left = iD;
            d.parent = iA;
            a.bounds = Aabb::merged(c.bounds, d.bounds);
            b.bounds = Aabb::merged(a.bounds, e.bounds);
            a.height = 1 + std::max(c.height, d.height);
            b.height = 1 + std::max(a.height, e.height);
        }
        return iB;
    }

    return iA;
}

bool DynamicBvh::validate() const {
    if (root_ == kInvalidProxy) {
        return leafCount_ == 0;
    }
    if (nodes_[static_cast<usize>(root_)].parent != kInvalidProxy) {
        return false;
    }
    usize visitedLeaves = 0;
    std::vector<i32> stack{root_};
    while (!stack.empty()) {
        const i32 idx = stack.back();
        stack.pop_back();
        const Node& node = nodes_[static_cast<usize>(idx)];
        if (node.isLeaf()) {
            if (node.height != 0 || node.right != kInvalidProxy) {
                return false;
            }
            ++visitedLeaves;
        } else {
            if (node.left < 0 || node.right < 0) {
                return false;
            }
            const Node& left = nodes_[static_cast<usize>(node.left)];
            const Node& right = nodes_[static_cast<usize>(node.right)];
            if (left.parent != idx || right.parent != idx) {
                return false;
            }
            if (node.height != 1 + std::max(left.height, right.height)) {
                return false;
            }
            if (!node.bounds.contains(left.bounds) || !node.bounds.contains(right.bounds)) {
                return false;
            }
            stack.push_back(node.left);
            stack.push_back(node.right);
        }
    }
    return visitedLeaves == leafCount_;
}

}  // namespace phi::scene
