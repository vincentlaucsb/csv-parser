#pragma once

#include <svgplot/bar_chart/ranked.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

// Local addition to the pinned svgplot renderer. Keep the same reader
// labels, typography and automatic dark theme as the ranked charts.
namespace benchmark_charts {
    struct BoxRow : svgplot::RankedBarRow {
        double low, q1, q3, high;
        std::size_t count;
    };

    // Callers validate the complete set of timed rounds first. Interpolate
    // elapsed times before converting to throughput so even-sized sets
    // agree with the archive's file size divided by median elapsed time.
    inline BoxRow distribution(svgplot::RankedBarRow reader, std::vector<double> times, double gigabytes = 0) {
        if (times.empty()) throw std::invalid_argument("Box plot requires timed samples");
        std::sort(times.begin(), times.end());
        const auto quartile = [&](double fraction) {
            const auto position = (times.size() - 1) * fraction;
            const auto i = static_cast<std::size_t>(position);
            return std::lerp(times[i], times[static_cast<std::size_t>(std::ceil(position))], position - i);
        };
        reader.value = quartile(0.5);
        if (gigabytes) {
            reader.value = gigabytes / reader.value;
            return {reader, gigabytes / times.back(), gigabytes / quartile(0.75),
                    gigabytes / quartile(0.25), gigabytes / times.front(), times.size()};
        }
        return {reader, times.front(), quartile(0.25), quartile(0.75), times.back(), times.size()};
    }

    inline std::string box_plot(const std::vector<BoxRow>& rows, const std::string& title,
                                const std::string& subtitle, const std::string& unit, bool elapsed = false) {
        if (rows.empty()) throw std::invalid_argument("Box plot requires at least one row");
        namespace draw = svgplot::detail;
        draw::ranked_validate_text(subtitle);
        const double width = std::max(940.0, draw::ranked_text_width(subtitle, 14) + 40);
        constexpr double left = 200, top = 106, step = 49;
        const double right = width - 260, bottom = top + step * rows.size();
        const auto widest = std::max_element(rows.begin(), rows.end(),
            [](const auto& a, const auto& b) { return a.high < b.high; });
        // File-open latencies span more than an order of magnitude.
        // Use a log axis there so short runs still have visible boxes.
        const auto fastest = std::min_element(rows.begin(), rows.end(),
            [](const auto& a, const auto& b) { return a.low < b.low; });
        const bool log_axis = elapsed && widest->high / fastest->low > 10;
        const svgplot::Bounds domain = log_axis
            ? svgplot::Bounds{std::log10(fastest->low) - 0.06, std::log10(widest->high) + 0.06}
            : svgplot::Bounds{0, widest->high * 1.03};
        const svgplot::LinearScale x(domain, {left, right});
        const auto position = [&](double value) { return x.map(log_axis ? std::log10(value) : value); };
        SVG::SVG root;
        draw::size_cartesian_plot(root, {0, width, 0, bottom + 38});
        draw::add_ranked_styles(root, svgplot::Theme::Auto);
        root.add_child<SVG::Title>(title);
        draw::ranked_text(root, 20, 31, title, 23, "start", "ranked-title", true);
        draw::ranked_text(root, width - 20, 31, unit + (log_axis ? " \xC2\xB7 log scale" : "") +
                          (elapsed ? " \xC2\xB7 lower is better" : " \xC2\xB7 higher is better"),
                          15, "end", "ranked-muted");
        draw::ranked_text(root, 20, 55, subtitle, 14, "start", "ranked-muted");
        const auto [fewest, most] = std::minmax_element(rows.begin(), rows.end(),
            [](const auto& a, const auto& b) { return a.count < b.count; });
        std::string count = std::to_string(fewest->count);
        if (fewest->count != most->count) count += "\xE2\x80\x93" + std::to_string(most->count);
        count += elapsed ? " round means" : " runs";
        draw::ranked_text(root, 20, 89, count + " per case", 14, "start", "ranked-muted", true);
        draw::ranked_text(root, left, 89, "Box shows middle 50% \xC2\xB7 whiskers show full range",
                          14, "start", "ranked-muted");
        draw::ranked_text(root, width - 164, 89, "Median", 14, "end", "ranked-muted", true);
        draw::ranked_text(root, width - 20, 89, "Min \xE2\x80\x93 max", 14, "end", "ranked-muted", true);
        const auto grid = [&](double tick) {
            const double at = position(tick);
            if (at < left || at > right) return;
            root.add_child<SVG::Line>(at, at, top, bottom)->set_attr("class", "ranked-grid");
            draw::ranked_text(root, at, bottom + 23, draw::ranked_value(tick, {}), 13, "middle", "ranked-muted");
        };
        if (log_axis) {
            for (double decade = std::floor(domain.min); decade <= domain.max; ++decade)
                for (int factor : {1, 2, 5}) grid(factor * std::pow(10.0, decade));
        } else {
            for (double tick : x.nice_ticks(6)) grid(tick);
        }
        std::string description = title + ". " + subtitle + ". " + count + " per case.";
        if (log_axis) description += " Logarithmic axis.";
        double y = top + step / 2;
        std::string group;
        for (const auto& row : rows) {
            const auto ink = row.highlight ? "var(--ranked-highlight)" : "var(--ranked-muted)";
            const auto mark = [&](double a, double b, double half, const char* stroke) {
                root.add_child<SVG::Line>(position(a), position(b), y - half, y + half)
                    ->set_attrs({{"stroke", ink}, {"stroke-width", stroke}});
            };
            auto* divider = root.add_child<SVG::Line>(20, width - 20, y - step / 2, y - step / 2);
            divider->set_attr("class", "ranked-grid");
            if (elapsed && !group.empty() && group != row.sublabel) divider->set_attr("stroke-width", "3");
            group = row.sublabel;
            draw::ranked_text(root, 20, y - 1, row.label, 16, "start", "reader", row.highlight);
            draw::ranked_text(root, 20, y + 15, row.sublabel, 13, "start", "ranked-muted");
            mark(row.low, row.q1, 0, "1.7");
            mark(row.q3, row.high, 0, "1.7");
            mark(row.low, row.low, 5, "1.7");
            mark(row.high, row.high, 5, "1.7");
            root.add_child<SVG::Rect>(position(row.q1), y - 9, position(row.q3) - position(row.q1), 18)
                ->set_attrs({{"stroke", ink}, {"fill", ink}, {"fill-opacity", "0.22"}, {"stroke-width", "1.5"}});
            mark(row.value, row.value, 11, "3");
            const auto middle = draw::ranked_value(row.value, unit);
            const auto range = draw::ranked_value(row.low, {}) + " \xE2\x80\x93 " + draw::ranked_value(row.high, {});
            draw::ranked_text(root, width - 164, y + 5, middle, 16, "end", "value", true);
            draw::ranked_text(root, width - 20, y + 5, range, 15, "end", "ranked-muted");
            description += " " + row.label + ", " + row.sublabel + ", median " + middle + ", range " + range + ".";
            y += step;
        }
        root.set_attrs({{"role", "img"}, {"aria-label", description}});
        return svgplot::Chart(std::move(root)).str();
    }
}
