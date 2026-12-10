#include "pch.h"
#include "WrapPanel.h"
#if __has_include("WrapPanel.g.cpp")
#include "WrapPanel.g.cpp"
#endif

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using Windows::Foundation::Size;

namespace winrt::EosPanel::implementation
{
    Size WrapPanel::MeasureOverride(Size const& available)
    {
        float lineWidth = 0, lineHeight = 0, width = 0, height = 0;
        for (UIElement const& child : Children())
        {
            child.Measure({ available.Width, INFINITY });
            if (child.Visibility() != Visibility::Visible)
                continue;
            Size d = child.DesiredSize();
            if (lineWidth > 0 && lineWidth + kColumnSpacing + d.Width > available.Width)
            {
                width = std::max(width, lineWidth);
                height += lineHeight + kRowSpacing;
                lineWidth = lineHeight = 0;
            }
            lineWidth += (lineWidth > 0 ? kColumnSpacing : 0) + d.Width;
            lineHeight = std::max(lineHeight, d.Height);
        }
        width = std::max(width, lineWidth);
        height += lineHeight;
        return { std::isinf(available.Width) ? width : std::min(width, available.Width), height };
    }

    Size WrapPanel::ArrangeOverride(Size const& final)
    {
        // First split the children into lines, then place each line with its items centred vertically.
        struct Line { uint32_t first, count; float height; };
        std::vector<Line> lines;
        auto children = Children();
        float lineWidth = 0;
        for (uint32_t i = 0; i < children.Size(); i++)
        {
            UIElement child = children.GetAt(i);
            if (child.Visibility() != Visibility::Visible)
                continue;
            Size d = child.DesiredSize();
            if (lines.empty() || (lineWidth > 0 && lineWidth + kColumnSpacing + d.Width > final.Width))
            {
                lines.push_back({ i, 0, 0 });
                lineWidth = 0;
            }
            Line& line = lines.back();
            line.count = i - line.first + 1;
            line.height = std::max(line.height, d.Height);
            lineWidth += (lineWidth > 0 ? kColumnSpacing : 0) + d.Width;
        }
        float y = 0;
        for (const Line& line : lines)
        {
            float x = 0;
            for (uint32_t i = line.first; i < line.first + line.count; i++)
            {
                UIElement child = children.GetAt(i);
                if (child.Visibility() != Visibility::Visible)
                    continue;
                Size d = child.DesiredSize();
                child.Arrange({ x, y + (line.height - d.Height) / 2, d.Width, d.Height });
                x += d.Width + kColumnSpacing;
            }
            y += line.height + kRowSpacing;
        }
        for (UIElement const& child : children)
            if (child.Visibility() != Visibility::Visible)
                child.Arrange({ 0, 0, 0, 0 });
        return final;
    }
}
