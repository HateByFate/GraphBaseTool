// Общий минимальный SVG-холст для headless-трассировок (без GUI и зависимостей).
//
// Внутренний SVG-рендер ImageMagick (через него кадры превращаются в GIF)
// игнорирует `stroke` у тонких фигур и рисует <line> чёрным. Поэтому толстые
// линии и стрелки здесь — залитые полигоны, а не stroke: в браузере и в GIF
// результат одинаковый.
#pragma once

#include <cmath>
#include <iomanip>
#include <ostream>
#include <sstream>
#include <string>

namespace trace_svg {

struct Point {
    double x;
    double y;
};

// Число для атрибутов SVG: без экспоненты и локали.
inline std::string coordinate(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << value;
    return out.str();
}

// Экранирование текста: холст общий, и любой будущий label с `&` или `<`
// не должен молча ломать кадр.
inline std::string escape_xml(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (const char symbol : value) {
        switch (symbol) {
            case '&':
                escaped += "&amp;";
                break;
            case '<':
                escaped += "&lt;";
                break;
            case '>':
                escaped += "&gt;";
                break;
            default:
                escaped += symbol;
                break;
        }
    }
    return escaped;
}

// Подпись значения. Бесконечность печатается как `inf`: символ `∞` в
// ImageMagick зависит от шрифта, а `inf` читается всегда.
inline std::string number(double value, int precision = 1) {
    if (std::isnan(value)) {
        return "nan";
    }
    if (!std::isfinite(value)) {
        return value < 0.0 ? "-inf" : "inf";
    }
    std::ostringstream out;
    out << std::fixed << std::setprecision(precision) << value;
    return out.str();
}

class Canvas {
public:
    Canvas(std::ostream& out, double width, double height)
        : out_(out), width_(width), height_(height) {}

    void begin(const char* background = "#0d1117") {
        out_ << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        out_ << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << coordinate(width_)
             << "\" height=\"" << coordinate(height_) << "\" viewBox=\"0 0 "
             << coordinate(width_) << " " << coordinate(height_) << "\">\n";
        rect(0.0, 0.0, width_, height_, background);
    }

    void end() { out_ << "</svg>\n"; }

    void rect(double x, double y, double width, double height, const char* fill) {
        out_ << "<rect x=\"" << coordinate(x) << "\" y=\"" << coordinate(y) << "\" width=\""
             << coordinate(width) << "\" height=\"" << coordinate(height) << "\" fill=\"" << fill
             << "\"/>\n";
    }

    void circle(double cx, double cy, double radius, const char* fill) {
        out_ << "<circle cx=\"" << coordinate(cx) << "\" cy=\"" << coordinate(cy) << "\" r=\""
             << coordinate(radius) << "\" fill=\"" << fill << "\"/>\n";
    }

    void text(double x, double y, const std::string& value, double font_size, const char* fill,
              const char* anchor = "middle", bool bold = false) {
        out_ << "<text x=\"" << coordinate(x) << "\" y=\"" << coordinate(y)
             << "\" font-family=\"DejaVu Sans, sans-serif\" font-size=\"" << coordinate(font_size)
             << "\" fill=\"" << fill << "\" text-anchor=\"" << anchor << "\"";
        if (bold) {
            out_ << " font-weight=\"bold\"";
        }
        out_ << ">" << escape_xml(value) << "</text>\n";
    }

    // Толстая линия как залитый полигон: stroke в GIF-рендере ненадёжен.
    void thick_line(const Point& from, const Point& to, const char* color, double thickness) {
        const double dx = to.x - from.x;
        const double dy = to.y - from.y;
        const double length = std::hypot(dx, dy);
        if (length < 1e-9) {
            return;
        }
        const double nx = -dy / length * thickness / 2.0;
        const double ny = dx / length * thickness / 2.0;
        out_ << "<polygon points=\"" << coordinate(from.x + nx) << "," << coordinate(from.y + ny)
             << " " << coordinate(to.x + nx) << "," << coordinate(to.y + ny) << " "
             << coordinate(to.x - nx) << "," << coordinate(to.y - ny) << " "
             << coordinate(from.x - nx) << "," << coordinate(from.y - ny) << "\" fill=\"" << color
             << "\"/>\n";
    }

    // Линия со стрелкой на конце: ориентированный граф без stroke.
    void arrow(const Point& from, const Point& to, const char* color, double thickness,
               double head = 10.0) {
        const double dx = to.x - from.x;
        const double dy = to.y - from.y;
        const double length = std::hypot(dx, dy);
        if (length < 1e-9) {
            return;
        }
        const double ux = dx / length;
        const double uy = dy / length;
        // Древко укорачиваем так, чтобы остриё стрелки оставалось на конце.
        const Point shaft_to{to.x - ux * head * 0.8, to.y - uy * head * 0.8};
        thick_line(from, shaft_to, color, thickness);

        const double px = -uy * head * 0.45;
        const double py = ux * head * 0.45;
        const Point base{to.x - ux * head, to.y - uy * head};
        out_ << "<polygon points=\"" << coordinate(to.x) << "," << coordinate(to.y) << " "
             << coordinate(base.x + px) << "," << coordinate(base.y + py) << " "
             << coordinate(base.x - px) << "," << coordinate(base.y - py) << "\" fill=\"" << color
             << "\"/>\n";
    }

    [[nodiscard]] double width() const { return width_; }
    [[nodiscard]] double height() const { return height_; }

private:
    std::ostream& out_;
    double width_;
    double height_;
};

}  // namespace trace_svg
