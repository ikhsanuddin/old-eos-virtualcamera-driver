#pragma once
#include "WrapPanel.g.h"

namespace winrt::EosPanel::implementation
{
    struct WrapPanel : WrapPanelT<WrapPanel>
    {
        WrapPanel() = default;
        Windows::Foundation::Size MeasureOverride(Windows::Foundation::Size const& available);
        Windows::Foundation::Size ArrangeOverride(Windows::Foundation::Size const& final);

    private:
        static constexpr float kColumnSpacing = 16;
        static constexpr float kRowSpacing = 8;
    };
}

namespace winrt::EosPanel::factory_implementation
{
    struct WrapPanel : WrapPanelT<WrapPanel, implementation::WrapPanel> {};
}
