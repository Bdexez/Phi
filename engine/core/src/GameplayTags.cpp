#include <phi/core/GameplayTags.hpp>

#include <algorithm>

namespace phi {

GameplayTag::GameplayTag(std::string_view name) {
    // Strip leading/trailing dots and reject empty segments cleanly.
    while (!name.empty() && name.front() == '.') {
        name.remove_prefix(1);
    }
    while (!name.empty() && name.back() == '.') {
        name.remove_suffix(1);
    }
    if (name.empty()) {
        return;
    }
    name_ = std::string(name);
    hash_ = fnv1a(name_);

    // Precompute every dot-separated prefix hash so matchesTag() is fast and allocation-free.
    usize pos = 0;
    while (pos < name_.size()) {
        const usize dot = name_.find('.', pos);
        const usize end = dot == std::string::npos ? name_.size() : dot;
        if (end > 0) {
            ancestorHashes_.push_back(fnv1a(std::string_view(name_).substr(0, end)));
        }
        if (dot == std::string::npos) {
            break;
        }
        pos = dot + 1;
    }
}

GameplayTag GameplayTag::parent() const {
    const usize dot = name_.rfind('.');
    if (dot == std::string::npos) {
        return {};
    }
    return GameplayTag(std::string_view(name_).substr(0, dot));
}

bool GameplayTag::matchesTag(const GameplayTag& other) const {
    if (!valid() || !other.valid()) {
        return false;
    }
    if (hash_ == other.hash_ && name_ == other.name_) {
        return true;
    }
    if (other.name_.size() >= name_.size()) {
        return false;
    }
    if (std::find(ancestorHashes_.begin(), ancestorHashes_.end(), other.hash_) == ancestorHashes_.end()) {
        return false;
    }
    // Confirm exact prefix match after hash hit (guards against theoretical hash collisions).
    return name_.starts_with(other.name_) && name_[other.name_.size()] == '.';
}

GameplayTagContainer::GameplayTagContainer(std::initializer_list<std::string_view> tags) {
    tags_.reserve(tags.size());
    for (const std::string_view name : tags) {
        addTag(GameplayTag(name));
    }
}

void GameplayTagContainer::addTag(const GameplayTag& tag) {
    if (!tag.valid() || hasTagExact(tag)) {
        return;
    }
    tags_.push_back(tag);
}

bool GameplayTagContainer::removeTag(const GameplayTag& tag) {
    const usize removed =
        std::erase_if(tags_, [&](const GameplayTag& existing) { return existing.matchesTagExact(tag); });
    return removed > 0;
}

void GameplayTagContainer::appendTags(const GameplayTagContainer& other) {
    for (const GameplayTag& tag : other.tags_) {
        addTag(tag);
    }
}

bool GameplayTagContainer::hasTag(const GameplayTag& tag) const {
    if (!tag.valid()) {
        return false;
    }
    return std::any_of(tags_.begin(), tags_.end(),
                       [&](const GameplayTag& existing) { return existing.matchesTag(tag); });
}

bool GameplayTagContainer::hasTagExact(const GameplayTag& tag) const {
    if (!tag.valid()) {
        return false;
    }
    return std::any_of(tags_.begin(), tags_.end(),
                       [&](const GameplayTag& existing) { return existing.matchesTagExact(tag); });
}

bool GameplayTagContainer::hasAny(const GameplayTagContainer& other) const {
    return std::any_of(other.tags_.begin(), other.tags_.end(),
                       [this](const GameplayTag& tag) { return hasTag(tag); });
}

bool GameplayTagContainer::hasAnyExact(const GameplayTagContainer& other) const {
    return std::any_of(other.tags_.begin(), other.tags_.end(),
                       [this](const GameplayTag& tag) { return hasTagExact(tag); });
}

bool GameplayTagContainer::hasAll(const GameplayTagContainer& other) const {
    return std::all_of(other.tags_.begin(), other.tags_.end(),
                       [this](const GameplayTag& tag) { return hasTag(tag); });
}

bool GameplayTagContainer::hasAllExact(const GameplayTagContainer& other) const {
    return std::all_of(other.tags_.begin(), other.tags_.end(),
                       [this](const GameplayTag& tag) { return hasTagExact(tag); });
}

}  // namespace phi
