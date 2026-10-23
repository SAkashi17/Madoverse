// madoverse-make-markers: printable ArUco markers for the stereo mode's box (M14,
// docs/madoverse/phone-markers.md). Writes a vector PDF at the exact physical size (print at 100 %),
// one PNG per marker, and with --check renders the same drawing and finds every marker with OpenCV.
#include "madoverse/aruco.hpp"
#include "madoverse/marker_pose.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

constexpr double kPointsPerMm = 72.0 / 25.4;

struct Item {
    int id = 0;
    std::string label;
    double sizeMm = 0; // the black square
};

// The drawing of one page in millimetres, origin at the bottom-left of the paper.
struct Rect {
    double x, y, w, h;
};
struct Text {
    double x, y, sizePt;
    std::string text;
};
struct Expected {
    int id;
    std::array<cv::Point2d, 4> cornersMm; // top-left, top-right, bottom-right, bottom-left
};
struct Page {
    std::vector<Rect> black;    // filled
    std::vector<Rect> outlines; // thin grey cut lines
    std::vector<std::array<double, 4>> lines; // x1 y1 x2 y2, black
    std::vector<Text> texts;
    std::vector<Expected> markers;
};

struct Paper {
    double width, height;
};

void usage() {
    std::cerr << "usage: madoverse-make-markers --layout markers.json --output DIR [--paper a4|letter] [--check]\n"
                 "       madoverse-make-markers --ids 0-11,20 --size-mm 30 [--dictionary aruco_4x4_50] --output DIR [--paper a4|letter] [--check]\n";
}

std::vector<int> parseIds(const std::string& text) {
    std::vector<int> ids;
    std::stringstream in(text);
    std::string part;
    while (std::getline(in, part, ',')) {
        const auto dash = part.find('-');
        size_t used = 0;
        if (dash == std::string::npos) {
            ids.push_back(std::stoi(part, &used));
            if (used != part.size()) throw std::runtime_error("bad id: " + part);
        } else {
            const int a = std::stoi(part.substr(0, dash)), b = std::stoi(part.substr(dash + 1));
            if (a > b || b - a > 1000) throw std::runtime_error("bad id range: " + part);
            for (int i = a; i <= b; ++i) ids.push_back(i);
        }
    }
    std::sort(ids.begin(), ids.end());
    if (ids.empty() || std::adjacent_find(ids.begin(), ids.end()) != ids.end()) throw std::runtime_error("ids must be distinct and not empty");
    return ids;
}

std::string pdfText(const std::string& in) {
    std::string out;
    for (unsigned char c : in) {
        if (c == '(' || c == ')' || c == '\\') out += '\\';
        out += (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '?'; // Helvetica without embedding: ASCII only
    }
    return out;
}

std::string mmText(double mm) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(1) << mm << " mm";
    return o.str();
}

// One marker in a slot: "TOP" above, the marker with a white quiet zone of one cell inside a grey
// cut line, and "id | label | size" below. (x, y) is the bottom-left of the slot.
void drawMarker(Page& page, const Item& item, const cv::Mat& cells, double x, double y) {
    const int n = cells.rows;
    const double cell = item.sizeMm / n, quiet = cell;
    const double labelH = 6;
    const double mx = x + quiet, my = y + labelH + quiet; // bottom-left of the black square
    page.outlines.push_back({x, y + labelH, item.sizeMm + 2 * quiet, item.sizeMm + 2 * quiet});
    for (int r = 0; r < n; ++r) {
        const double rowY = my + (n - 1 - r) * cell; // row 0 is the top
        for (int c = 0; c < n;) {
            if (cells.at<unsigned char>(r, c) != 0) {
                ++c;
                continue;
            }
            int end = c;
            while (end < n && cells.at<unsigned char>(r, end) == 0) ++end;
            // Overlap the row below by 0.02 mm so renderers leave no hairline seams.
            page.black.push_back({mx + c * cell, rowY - (r + 1 < n ? 0.02 : 0), (end - c) * cell, cell + (r + 1 < n ? 0.02 : 0)});
            c = end;
        }
    }
    const double centre = x + quiet + item.sizeMm / 2;
    page.texts.push_back({centre - 3.5, y + labelH + item.sizeMm + 2 * quiet + 1.0, 6.5, "TOP"});
    std::string caption = "id " + std::to_string(item.id) + " | " + (item.label.empty() ? "" : item.label + " | ") + mmText(item.sizeMm);
    page.texts.push_back({x, y + 2.0, 6.5, caption});
    page.markers.push_back({item.id, {cv::Point2d(mx, my + item.sizeMm), cv::Point2d(mx + item.sizeMm, my + item.sizeMm),
                                      cv::Point2d(mx + item.sizeMm, my), cv::Point2d(mx, my)}});
}

void drawScaleBar(Page& page) {
    const double x = 15, y = 12;
    page.lines.push_back({x, y, x + 100, y});
    for (int i = 0; i <= 10; ++i) page.lines.push_back({x + 10.0 * i, y, x + 10.0 * i, y + (i % 5 == 0 ? 4 : 2)});
    page.texts.push_back({x, y + 5.5, 7, "100 mm: check with a ruler (print at 100 %, not fit to page)"});
}

std::vector<Page> layoutPages(const std::vector<Item>& items, const std::string& dictionary, const Paper& paper) {
    const double margin = 15, bottom = 25; // the scale bar lives below `bottom`
    std::vector<Page> pages(1);
    drawScaleBar(pages.back());
    double x = margin, rowTop = paper.height - margin, rowHeight = 0;
    for (const auto& item : items) {
        const cv::Mat cells = arucoCells(dictionary, item.id);
        const double quiet = item.sizeMm / cells.rows;
        const double w = std::max(item.sizeMm + 2 * quiet, 40.0), h = item.sizeMm + 2 * quiet + 6 + 4;
        if (w > paper.width - 2 * margin || h > paper.height - margin - bottom)
            throw std::runtime_error("marker " + std::to_string(item.id) + " does not fit on the paper");
        if (x + w > paper.width - margin) {
            x = margin;
            rowTop -= rowHeight + 4;
            rowHeight = 0;
        }
        if (rowTop - h < bottom) {
            pages.emplace_back();
            drawScaleBar(pages.back());
            x = margin;
            rowTop = paper.height - margin;
            rowHeight = 0;
        }
        drawMarker(pages.back(), item, cells, x, rowTop - h);
        x += w + 6;
        rowHeight = std::max(rowHeight, h);
    }
    return pages;
}

std::string pdfContent(const Page& page) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(3);
    auto pt = [](double mm) { return mm * kPointsPerMm; };
    o << "0 g\n";
    for (const auto& r : page.black) o << pt(r.x) << ' ' << pt(r.y) << ' ' << pt(r.w) << ' ' << pt(r.h) << " re\n";
    o << "f\n0.6 G 0.3 w\n";
    for (const auto& r : page.outlines) o << pt(r.x) << ' ' << pt(r.y) << ' ' << pt(r.w) << ' ' << pt(r.h) << " re S\n";
    o << "0 G 0.5 w\n";
    for (const auto& l : page.lines) o << pt(l[0]) << ' ' << pt(l[1]) << " m " << pt(l[2]) << ' ' << pt(l[3]) << " l S\n";
    for (const auto& t : page.texts)
        o << "BT /F1 " << t.sizePt << " Tf " << pt(t.x) << ' ' << pt(t.y) << " Td (" << pdfText(t.text) << ") Tj ET\n";
    return o.str();
}

// A minimal PDF 1.4: Helvetica (a standard font, not embedded), one content stream per page, no
// dates or ids, so the same input gives the same bytes.
void writePdf(const std::vector<Page>& pages, const Paper& paper, const fs::path& path) {
    std::vector<std::string> objects;
    objects.push_back("<< /Type /Catalog /Pages 2 0 R >>");
    std::string kids;
    for (size_t i = 0; i < pages.size(); ++i) kids += std::to_string(4 + 2 * i) + " 0 R ";
    objects.push_back("<< /Type /Pages /Kids [ " + kids + "] /Count " + std::to_string(pages.size()) + " >>");
    objects.push_back("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>");
    std::ostringstream box;
    box << std::fixed << std::setprecision(4) << "[0 0 " << paper.width * kPointsPerMm << ' ' << paper.height * kPointsPerMm << ']';
    for (size_t i = 0; i < pages.size(); ++i) {
        objects.push_back("<< /Type /Page /Parent 2 0 R /MediaBox " + box.str() + " /Resources << /Font << /F1 3 0 R >> >> /Contents " +
                          std::to_string(5 + 2 * i) + " 0 R >>");
        const std::string content = pdfContent(pages[i]);
        objects.push_back("<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "endstream");
    }
    std::string out = "%PDF-1.4\n";
    std::vector<size_t> offsets;
    for (size_t i = 0; i < objects.size(); ++i) {
        offsets.push_back(out.size());
        out += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const size_t xref = out.size();
    out += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
    for (size_t o : offsets) {
        char line[24];
        std::snprintf(line, sizeof line, "%010zu 00000 n \n", o);
        out += line;
    }
    out += "trailer\n<< /Size " + std::to_string(objects.size() + 1) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
    const fs::path temporary = path.string() + ".tmp";
    {
        std::ofstream file(temporary, std::ios::binary);
        file << out;
        if (!file) throw std::runtime_error("cannot write " + temporary.string());
    }
    fs::rename(temporary, path);
}

// The same drawing as pixels (text left out), white paper, pxPerMm pixels per millimetre.
cv::Mat renderPage(const Page& page, const Paper& paper, double pxPerMm) {
    const int w = static_cast<int>(std::lround(paper.width * pxPerMm)), h = static_cast<int>(std::lround(paper.height * pxPerMm));
    cv::Mat image(h, w, CV_8UC1, cv::Scalar(255));
    constexpr int shift = 4;
    auto px = [&](double xMm, double yMm) {
        return cv::Point(static_cast<int>(std::lround(xMm * pxPerMm * (1 << shift))),
                         static_cast<int>(std::lround((paper.height - yMm) * pxPerMm * (1 << shift))));
    };
    // OpenCV fills the pixels whose centres are on or inside the polygon, so a polygon from a to b
    // covers [a - 0.5, b + 0.5]: pull the far edges in by a pixel to cover exactly [a - 0.5, b - 0.5].
    auto fixed = [&](double v) { return static_cast<int>(std::lround(v * (1 << shift))); };
    for (const auto& r : page.black) {
        const double x0 = r.x * pxPerMm, x1 = (r.x + r.w) * pxPerMm - 1;
        const double y0 = (paper.height - r.y - r.h) * pxPerMm, y1 = (paper.height - r.y) * pxPerMm - 1;
        const std::vector<cv::Point> quad{{fixed(x0), fixed(y0)}, {fixed(x1), fixed(y0)}, {fixed(x1), fixed(y1)}, {fixed(x0), fixed(y1)}};
        cv::fillConvexPoly(image, quad, cv::Scalar(0), cv::LINE_AA, shift);
    }
    for (const auto& r : page.outlines) {
        const std::vector<cv::Point> quad{px(r.x, r.y), px(r.x + r.w, r.y), px(r.x + r.w, r.y + r.h), px(r.x, r.y + r.h)};
        cv::polylines(image, quad, true, cv::Scalar(160), 1, cv::LINE_AA, shift);
    }
    for (const auto& l : page.lines) cv::line(image, px(l[0], l[1]), px(l[2], l[3]), cv::Scalar(0), 1, cv::LINE_AA, shift);
    return image;
}

// Every marker of the page is found once, with its id, and its corners where they were drawn.
bool checkPage(const Page& page, const Paper& paper, const std::string& dictionary, const fs::path& preview, int pageNumber) {
    const double pxPerMm = 8;
    const cv::Mat image = renderPage(page, paper, pxPerMm);
    cv::imwrite(preview.string(), image);
    const auto found = arucoDetect(image, dictionary);
    bool ok = found.size() == page.markers.size();
    double worst = 0;
    for (const auto& e : page.markers) {
        const auto it = std::find_if(found.begin(), found.end(), [&](const ArucoFound& f) { return f.id == e.id; });
        if (it == found.end()) {
            std::cerr << "page " << pageNumber << ": marker " << e.id << " not found\n";
            ok = false;
            continue;
        }
        for (int j = 0; j < 4; ++j) {
            // Pixel centres at integers: the drawn edge at x mm is at x * pxPerMm - 0.5.
            const cv::Point2d expected(e.cornersMm[j].x * pxPerMm - 0.5, (paper.height - e.cornersMm[j].y) * pxPerMm - 0.5);
            worst = std::max(worst, cv::norm(it->corners[j] - expected));
        }
    }
    ok = ok && worst <= 0.5;
    std::cout << "check page " << pageNumber << ": " << found.size() << "/" << page.markers.size() << " markers found, corner error max "
              << std::fixed << std::setprecision(2) << worst << " px at " << pxPerMm << " px/mm" << (ok ? "" : " FAILED") << "\n";
    return ok;
}

void writeMarkerPng(const Item& item, const std::string& dictionary, const fs::path& path) {
    const cv::Mat cells = arucoCells(dictionary, item.id);
    cv::Mat framed(cells.rows + 2, cells.cols + 2, CV_8UC1, cv::Scalar(255));
    cells.copyTo(framed(cv::Rect(1, 1, cells.cols, cells.rows)));
    cv::Mat big;
    cv::resize(framed, big, {}, 40, 40, cv::INTER_NEAREST);
    cv::imwrite(path.string(), big);
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::string layoutPath, output, ids, dictionary = "aruco_4x4_50", paperName = "a4";
        double sizeMm = 0;
        bool check = false;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            auto value = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error(a + " needs a value");
                return argv[++i];
            };
            if (a == "--layout") layoutPath = value();
            else if (a == "--output") output = value();
            else if (a == "--ids") ids = value();
            else if (a == "--size-mm") sizeMm = std::stod(value());
            else if (a == "--dictionary") dictionary = value();
            else if (a == "--paper") paperName = value();
            else if (a == "--check") check = true;
            else {
                usage();
                return 1;
            }
        }
        if (output.empty() || layoutPath.empty() == ids.empty()) {
            usage();
            return 1;
        }
        if (!arucoAvailable()) throw std::runtime_error("this OpenCV has no ArUco (OpenCV 4.7+, or opencv_contrib's aruco with 4.6)");
        const Paper paper = paperName == "a4" ? Paper{210, 297} : paperName == "letter" ? Paper{215.9, 279.4} : Paper{0, 0};
        if (paper.width == 0) throw std::runtime_error("--paper is a4 or letter");

        std::vector<Item> items;
        if (!layoutPath.empty()) {
            if (sizeMm != 0) throw std::runtime_error("--size-mm comes from the layout; leave it out");
            const MarkerLayout layout = loadMarkerLayout(layoutPath);
            dictionary = layout.dictionary;
            for (const auto& m : layout.markers) items.push_back({m.id, m.label, m.side() * 1000});
            std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.id < b.id; });
        } else {
            const int size = markerDictionarySize(dictionary);
            if (size == 0) throw std::runtime_error("unknown dictionary " + dictionary);
            if (!(sizeMm >= 5 && sizeMm <= 180)) throw std::runtime_error("--size-mm is 5 to 180");
            for (int id : parseIds(ids)) {
                if (id < 0 || id >= size) throw std::runtime_error("id " + std::to_string(id) + " outside " + dictionary);
                items.push_back({id, "", sizeMm});
            }
        }

        const std::vector<Page> pages = layoutPages(items, dictionary, paper);
        fs::create_directories(output);
        writePdf(pages, paper, fs::path(output) / "markers.pdf");
        for (const auto& item : items) writeMarkerPng(item, dictionary, fs::path(output) / ("marker-" + std::to_string(item.id) + ".png"));
        std::cout << "wrote " << (fs::path(output) / "markers.pdf").string() << ": " << items.size() << " markers (" << dictionary << ") on "
                  << pages.size() << " page(s), " << paperName << "\n";
        if (check) {
            bool ok = true;
            for (size_t i = 0; i < pages.size(); ++i)
                ok = checkPage(pages[i], paper, dictionary, fs::path(output) / ("page-" + std::to_string(i + 1) + ".png"), static_cast<int>(i + 1)) && ok;
            return ok ? 0 : 3;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "madoverse-make-markers: " << e.what() << "\n";
        return 1;
    }
}
