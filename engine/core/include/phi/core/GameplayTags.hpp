#pragma once

#include <phi/core/TypeId.hpp>
#include <phi/core/Types.hpp>

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace phi {

/// Hierarchical dot-separated identifier (UE5 FGameplayTag), e.g.
/// "Status.Debuff.Stunned". A tag matches itself and every ancestor prefix
/// ("Status.Debuff", "Status").
class GameplayTag {
public:
    GameplayTag() = default;
    explicit GameplayTag(std::string_view name);

    [[nodiscard]] bool valid() const { return !name_.empty(); }
    explicit operator bool() const { return valid(); }

    [[nodiscard]] const std::string& name() const { return name_; }
    [[nodiscard]] u64 hash() const { return hash_; }

    /// Direct parent tag ("A.B.C" -> "A.B"), or an invalid tag for a root tag.
    [[nodiscard]] GameplayTag parent() const;

    /// True when `*this` is equal to `other` or is a descendant of `other`
    /// ("Status.Debuff.Stunned".matchesTag("Status.Debuff") == true).
    [[nodiscard]] bool matchesTag(const GameplayTag& other) const;

    /// True only when both tags are identical.
    [[nodiscard]] bool matchesTagExact(const GameplayTag& other) const {
        return hash_ == other.hash_ && name_ == other.name_;
    }

    bool operator==(const GameplayTag& other) const { return matchesTagExact(other); }
    bool operator!=(const GameplayTag& other) const { return !(*this == other); }
    bool operator<(const GameplayTag& other) const { return name_ < other.name_; }

private:
    std::string name_;
    u64 hash_ = 0;
    std::vector<u64> ancestorHashes_;  ///< Includes own hash for O(depth) hierarchical matching.
};

/// Collection of GameplayTags with hierarchical set queries (UE5 FGameplayTagContainer).
/// Suitable directly as an ECS component for gameplay state, abilities, and filtering.
class GameplayTagContainer {
public:
    GameplayTagContainer() = default;
    GameplayTagContainer(std::initializer_list<std::string_view> tags);

    void addTag(const GameplayTag& tag);
    void addTag(std::string_view name) { addTag(GameplayTag(name)); }
    bool removeTag(const GameplayTag& tag);
    bool removeTag(std::string_view name) { return removeTag(GameplayTag(name)); }
    void appendTags(const GameplayTagContainer& other);
    void clear() { tags_.clear(); }

    [[nodiscard]] bool empty() const { return tags_.empty(); }
    [[nodiscard]] usize size() const { return tags_.size(); }
    [[nodiscard]] const std::vector<GameplayTag>& tags() const { return tags_; }

    /// Hierarchical match: true if any tag in this container matches `tag`.
    [[nodiscard]] bool hasTag(const GameplayTag& tag) const;
    [[nodiscard]] bool hasTag(std::string_view name) const { return hasTag(GameplayTag(name)); }
    [[nodiscard]] bool hasTagExact(const GameplayTag& tag) const;
    [[nodiscard]] bool hasTagExact(std::string_view name) const {
        return hasTagExact(GameplayTag(name));
    }

    [[nodiscard]] bool hasAny(const GameplayTagContainer& other) const;
    [[nodiscard]] bool hasAnyExact(const GameplayTagContainer& other) const;
    [[nodiscard]] bool hasAll(const GameplayTagContainer& other) const;
    [[nodiscard]] bool hasAllExact(const GameplayTagContainer& other) const;

private:
    std::vector<GameplayTag> tags_;
};

}  // namespace phi
