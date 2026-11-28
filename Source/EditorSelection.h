#pragma once

namespace pmm {
// ComboBox IDs are one-based; zero means no valid selection. Never convert
// an unchecked ID to an unsigned index.
constexpr unsigned selectionIndex(int id, unsigned count) noexcept {
    return id > 0 && unsigned(id) <= count ? unsigned(id - 1) : 0u;
}

// JUCE 8.0.9 changeItemText changes the menu item's text but not the label.
// Preserve the numeric ID before editing any labels and explicitly restore it.
template<class Combo, class Labels, class Notification>
void refreshGroupLabels(Combo& combo, unsigned selected, const Labels& labels,
                        Notification silent) {
    for (unsigned i=0;i<labels.size();++i)
        if (combo.getItemText(int(i)) != labels[i])
            combo.changeItemText(int(i+1),labels[i]);
    combo.setSelectedId(int(selected+1),silent);
}
}
