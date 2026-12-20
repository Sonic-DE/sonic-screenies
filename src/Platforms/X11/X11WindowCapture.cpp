/* SPDX-FileCopyrightText: 2026 Spectacle contributors
 * SPDX-License-Identifier: LGPL-2.0-or-later
 */
#include "X11WindowCapture.h"

#include <QColor>
#include <QPainter>
#include <QRegion>
#include <QSysInfo>
#include <QThread>

#include <xcb/composite.h>
#include <xcb/shape.h>
#include <xcb/xcb_image.h>

#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

namespace X11 {
namespace {

    struct FreeDeleter {
        void operator()(void* pointer) const
        {
            std::free(pointer);
        }
    };
    template <typename T>
    using Reply = std::unique_ptr<T, FreeDeleter>;

    struct Pixmap {
        xcb_connection_t* connection;
        xcb_window_t window;
        xcb_pixmap_t id = XCB_NONE;
        ~Pixmap()
        {
            if (id != XCB_NONE) {
                xcb_free_pixmap(connection, id);
            }
            xcb_flush(connection);
        }
        bool name()
        {
            const auto candidate = xcb_generate_id(connection);
            Reply<xcb_generic_error_t> error(xcb_request_check(connection,
                xcb_composite_name_window_pixmap_checked(connection, window, candidate)));
            if (error) {
                return false;
            }
            id = candidate;
            return true;
        }
        // SonicWin redirects the WM frame hierarchy, not necessarily each
        // client separately, so fall back to the nearest redirected ancestor.
        bool nameNearest()
        {
            for (int depth = 0; !name(); ++depth) {
                Reply<xcb_query_tree_reply_t> tree(xcb_query_tree_reply(connection,
                    xcb_query_tree(connection, window), nullptr));
                if (depth >= 64 || !tree || tree->parent == tree->root || tree->parent == XCB_NONE) {
                    return false;
                }
                window = tree->parent;
            }
            return true;
        }
    };

    bool isVisible(xcb_connection_t* connection, xcb_window_t window)
    {
        Reply<xcb_get_window_attributes_reply_t> attributes(xcb_get_window_attributes_reply(connection,
            xcb_get_window_attributes(connection, window), nullptr));
        return attributes && attributes->map_state == XCB_MAP_STATE_VIEWABLE && attributes->_class == XCB_WINDOW_CLASS_INPUT_OUTPUT;
    }

    xcb_window_t topLevelWindow(xcb_connection_t* connection, xcb_window_t window)
    {
        for (int depth = 0; depth < 64; ++depth) {
            Reply<xcb_query_tree_reply_t> tree(xcb_query_tree_reply(connection,
                xcb_query_tree(connection, window), nullptr));
            if (!tree || tree->parent == XCB_NONE) {
                return XCB_NONE;
            }
            if (tree->parent == tree->root) {
                return window;
            }
            window = tree->parent;
        }
        return XCB_NONE;
    }

    QRect outerRect(const xcb_get_geometry_reply_t& geometry)
    {
        return QRect(geometry.x, geometry.y, geometry.width + 2 * geometry.border_width, geometry.height + 2 * geometry.border_width);
    }

    // The area a child of the root covers, in root coordinates.
    QRegion coveredRegion(xcb_connection_t* connection, xcb_window_t window, const xcb_get_geometry_reply_t& geometry)
    {
        const auto* shape = xcb_get_extension_data(connection, &xcb_shape_id);
        Reply<xcb_shape_get_rectangles_reply_t> bounds;
        if (shape && shape->present) {
            bounds.reset(xcb_shape_get_rectangles_reply(connection,
                xcb_shape_get_rectangles(connection, window, XCB_SHAPE_SK_BOUNDING), nullptr));
        }
        if (!bounds) {
            return outerRect(geometry);
        }
        QRegion region;
        const auto* rectangles = xcb_shape_get_rectangles_rectangles(bounds.get());
        for (int i = 0; i < xcb_shape_get_rectangles_rectangles_length(bounds.get()); ++i) {
            region += QRect(rectangles[i].x, rectangles[i].y, rectangles[i].width, rectangles[i].height);
        }
        return region.translated(geometry.x + geometry.border_width, geometry.y + geometry.border_width) & outerRect(geometry);
    }

    // Gives a window its own backing store while no compositor does. The X
    // server fills that store from the screen, so everything that isn't this
    // window's is cleared and repainted before anyone can read it.
    class TemporaryRedirection {
    public:
        TemporaryRedirection(xcb_connection_t* connection, xcb_window_t window)
            : m_connection(connection)
            , m_window(window)
        {
            xcb_grab_server(connection);
            QRegion hidden;
            m_isolated = redirect(hidden);
            xcb_ungrab_server(connection);
            xcb_flush(connection);
            if (m_isolated && !hidden.isEmpty()) {
                // Nothing announces that the window has finished repainting.
                QThread::msleep(300);
            }
        }
        ~TemporaryRedirection()
        {
            if (m_redirected) {
                xcb_composite_unredirect_window(m_connection, m_window, XCB_COMPOSITE_REDIRECT_AUTOMATIC);
                xcb_flush(m_connection);
            }
        }
        Q_DISABLE_COPY_MOVE(TemporaryRedirection)

        bool isIsolated() const
        {
            return m_isolated;
        }

    private:
        bool redirect(QRegion& hidden)
        {
            Reply<xcb_get_geometry_reply_t> geometry(xcb_get_geometry_reply(m_connection,
                xcb_get_geometry(m_connection, m_window), nullptr));
            if (!geometry || !isVisible(m_connection, m_window)) {
                return false;
            }
            Reply<xcb_get_geometry_reply_t> root(xcb_get_geometry_reply(m_connection,
                xcb_get_geometry(m_connection, geometry->root), nullptr));
            Reply<xcb_query_tree_reply_t> siblings(xcb_query_tree_reply(m_connection,
                xcb_query_tree(m_connection, geometry->root), nullptr));
            if (!root || !siblings) {
                return false;
            }
            QRegion visible = coveredRegion(m_connection, m_window, *geometry) & QRect(0, 0, root->width, root->height);
            // Children are listed from bottom to top.
            const auto* children = xcb_query_tree_children(siblings.get());
            bool above = false;
            for (int i = 0; i < xcb_query_tree_children_length(siblings.get()); ++i) {
                if (children[i] == m_window) {
                    above = true;
                } else if (above && isVisible(m_connection, children[i])) {
                    Reply<xcb_get_geometry_reply_t> other(xcb_get_geometry_reply(m_connection,
                        xcb_get_geometry(m_connection, children[i]), nullptr));
                    if (!other) {
                        return false;
                    }
                    visible -= coveredRegion(m_connection, children[i], *other);
                }
            }
            if (!above) {
                return false;
            }

            Reply<xcb_generic_error_t> error(xcb_request_check(m_connection,
                xcb_composite_redirect_window_checked(m_connection, m_window, XCB_COMPOSITE_REDIRECT_AUTOMATIC)));
            if (error) {
                return false;
            }
            m_redirected = true;
            Pixmap pixmap{m_connection, m_window};
            if (!pixmap.name()) {
                return false;
            }
            const auto outer = outerRect(*geometry);
            hidden = QRegion(outer) - visible;
            if (hidden.isEmpty()) {
                return true;
            }
            const uint32_t black = 0;
            const auto gc = xcb_generate_id(m_connection);
            xcb_create_gc(m_connection, gc, pixmap.id, XCB_GC_FOREGROUND, &black);
            bool cleared = true;
            for (const auto& rect : hidden.translated(-outer.topLeft())) {
                const xcb_rectangle_t rectangle = {int16_t(rect.x()), int16_t(rect.y()), uint16_t(rect.width()), uint16_t(rect.height())};
                Reply<xcb_generic_error_t> fillError(xcb_request_check(m_connection,
                    xcb_poly_fill_rectangle_checked(m_connection, pixmap.id, gc, 1, &rectangle)));
                cleared = cleared && !fillError;
            }
            xcb_free_gc(m_connection, gc);
            if (cleared) {
                repaint(m_window, outer.topLeft() + QPoint(geometry->border_width, geometry->border_width), hidden);
            }
            return cleared;
        }

        // Clearing an area paints only that window's own background, so each
        // descendant needs its own request.
        void repaint(xcb_window_t window, QPoint origin, const QRegion& hidden, int depth = 0)
        {
            Reply<xcb_get_geometry_reply_t> geometry(xcb_get_geometry_reply(m_connection,
                xcb_get_geometry(m_connection, window), nullptr));
            if (depth >= 64 || !geometry || !isVisible(m_connection, window)) {
                return;
            }
            const auto area = hidden & QRect(origin, QSize(geometry->width, geometry->height));
            if (area.isEmpty()) {
                return;
            }
            for (const auto& rect : area.translated(-origin)) {
                xcb_clear_area(m_connection, true, window, rect.x(), rect.y(), rect.width(), rect.height());
            }
            Reply<xcb_query_tree_reply_t> tree(xcb_query_tree_reply(m_connection,
                xcb_query_tree(m_connection, window), nullptr));
            if (!tree) {
                return;
            }
            const auto* children = xcb_query_tree_children(tree.get());
            for (int i = 0; i < xcb_query_tree_children_length(tree.get()); ++i) {
                Reply<xcb_get_geometry_reply_t> child(xcb_get_geometry_reply(m_connection,
                    xcb_get_geometry(m_connection, children[i]), nullptr));
                if (child) {
                    repaint(children[i], origin + QPoint(child->x + child->border_width, child->y + child->border_width), area, depth + 1);
                }
            }
        }

        xcb_connection_t* m_connection;
        xcb_window_t m_window;
        bool m_redirected = false;
        bool m_isolated = false;
    };

    WindowImage readWindow(xcb_connection_t* connection, xcb_window_t window)
    {
        Reply<xcb_get_geometry_reply_t> geometry(xcb_get_geometry_reply(connection,
            xcb_get_geometry(connection, window), nullptr));
        if (!geometry || window == geometry->root || !geometry->width || !geometry->height) {
            return {};
        }
        Reply<xcb_get_window_attributes_reply_t> attributes(xcb_get_window_attributes_reply(connection,
            xcb_get_window_attributes(connection, window), nullptr));
        if (!attributes || attributes->map_state != XCB_MAP_STATE_VIEWABLE) {
            return {};
        }
        Reply<xcb_translate_coordinates_reply_t> position(xcb_translate_coordinates_reply(connection,
            xcb_translate_coordinates(connection, window, geometry->root, 0, 0), nullptr));
        if (!position || !position->same_screen) {
            return {};
        }

        Pixmap pixmap{connection, window};
        if (!pixmap.nameNearest()) {
            return {};
        }

        Reply<xcb_get_geometry_reply_t> sourceGeometry(xcb_get_geometry_reply(connection,
            xcb_get_geometry(connection, pixmap.window), nullptr));
        Reply<xcb_translate_coordinates_reply_t> localPosition(xcb_translate_coordinates_reply(connection,
            xcb_translate_coordinates(connection, window, pixmap.window, 0, 0), nullptr));
        if (!sourceGeometry || !localPosition || !localPosition->same_screen) {
            return {};
        }

        // Named pixmaps include the X border. Window geometry and cursor positions
        // refer to the interior, so read in local coordinates, not root coordinates.
        auto* native = xcb_image_get(connection, pixmap.id,
            localPosition->dst_x + sourceGeometry->border_width, localPosition->dst_y + sourceGeometry->border_width,
            geometry->width, geometry->height, ~0u, XCB_IMAGE_FORMAT_Z_PIXMAP);
        if (!native) {
            return {};
        }
        const auto destroyImage = [](xcb_image_t* image) { xcb_image_destroy(image); };
        std::unique_ptr<xcb_image_t, decltype(destroyImage)> ownedImage(native, destroyImage);
        const auto nativeOrder = QSysInfo::ByteOrder == QSysInfo::LittleEndian ? XCB_IMAGE_ORDER_LSB_FIRST : XCB_IMAGE_ORDER_MSB_FIRST;
        if (!native->data || native->bpp != 32 || native->byte_order != nativeOrder
            || (native->depth != 24 && native->depth != 32)
            || (geometry->depth != 24 && geometry->depth != 32)
            || (geometry->depth == 32 && native->depth != 32)) {
            return {};
        }
        // Reject unfamiliar channel layouts rather than interpreting them as ARGB.
        bool standardVisual = false;
        auto screens = xcb_setup_roots_iterator(xcb_get_setup(connection));
        for (; screens.rem; xcb_screen_next(&screens)) {
            auto depths = xcb_screen_allowed_depths_iterator(screens.data);
            for (; depths.rem; xcb_depth_next(&depths)) {
                auto visuals = xcb_depth_visuals_iterator(depths.data);
                for (; visuals.rem; xcb_visualtype_next(&visuals)) {
                    if (visuals.data->visual_id == attributes->visual) {
                        standardVisual = visuals.data->_class == XCB_VISUAL_CLASS_TRUE_COLOR
                            && visuals.data->red_mask == 0xff0000 && visuals.data->green_mask == 0xff00
                            && visuals.data->blue_mask == 0xff;
                    }
                }
            }
        }
        if (!standardVisual) {
            return {};
        }
        const auto format = geometry->depth == 32 ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32;
        QImage image = QImage(native->data, native->width, native->height, native->stride, format).copy();
        if (image.isNull()) {
            return {};
        }
        if (geometry->depth == 24) {
            // XRGB's unused byte is not an alpha channel.
            for (int y = 0; y < image.height(); ++y) {
                auto* pixels = reinterpret_cast<QRgb*>(image.scanLine(y));
                for (int x = 0; x < image.width(); ++x) {
                    pixels[x] |= 0xff000000;
                }
            }
        }
        const auto* shape = xcb_get_extension_data(connection, &xcb_shape_id);
        if (shape && shape->present) {
            Reply<xcb_shape_get_rectangles_reply_t> bounds(xcb_shape_get_rectangles_reply(connection,
                xcb_shape_get_rectangles(connection, window, XCB_SHAPE_SK_BOUNDING), nullptr));
            if (!bounds) {
                return {};
            }
            QRegion region;
            const auto* rectangles = xcb_shape_get_rectangles_rectangles(bounds.get());
            for (int i = 0; i < xcb_shape_get_rectangles_rectangles_length(bounds.get()); ++i) {
                const auto& rect = rectangles[i];
                region += QRect(rect.x, rect.y, rect.width, rect.height);
            }
            QImage shaped(image.size(), QImage::Format_ARGB32_Premultiplied);
            if (shaped.isNull()) {
                return {};
            }
            shaped.fill(Qt::transparent);
            QPainter painter(&shaped);
            painter.setClipRegion(region);
            painter.drawImage(0, 0, image);
            painter.end();
            image = shaped;
        }
        return {image, QPoint(position->dst_x, position->dst_y)};
    }

    WindowImage applyOpacity(xcb_connection_t* connection, xcb_window_t window, WindowImage capture)
    {
        if (capture.image.isNull()) {
            return capture;
        }
        constexpr char propertyName[] = "_NET_WM_WINDOW_OPACITY";
        Reply<xcb_intern_atom_reply_t> atom(xcb_intern_atom_reply(connection,
            xcb_intern_atom(connection, true, sizeof(propertyName) - 1, propertyName), nullptr));
        if (!atom || atom->atom == XCB_ATOM_NONE) {
            return capture;
        }
        Reply<xcb_get_property_reply_t> property(xcb_get_property_reply(connection,
            xcb_get_property(connection, false, window, atom->atom, XCB_ATOM_CARDINAL, 0, 1), nullptr));
        if (!property) {
            return {};
        }
        if (property->type == XCB_ATOM_CARDINAL && property->format == 32 && xcb_get_property_value_length(property.get()) == 4) {
            const auto opacity = *static_cast<const uint32_t*>(xcb_get_property_value(property.get()));
            if (opacity != std::numeric_limits<uint32_t>::max()) {
                capture.image = capture.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                QPainter painter(&capture.image);
                painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                painter.fillRect(capture.image.rect(), QColor::fromRgbF(0, 0, 0, double(opacity) / std::numeric_limits<uint32_t>::max()));
            }
        }
        return capture;
    }

} // namespace

WindowImage captureWindow(xcb_connection_t* connection, xcb_window_t window, bool includeDecorations)
{
    if (!connection || xcb_connection_has_error(connection) || window == XCB_NONE) {
        return {};
    }
    const auto* composite = xcb_get_extension_data(connection, &xcb_composite_id);
    if (!composite || !composite->present) {
        return {};
    }
    Reply<xcb_composite_query_version_reply_t> version(xcb_composite_query_version_reply(connection,
        xcb_composite_query_version(connection, 0, 4), nullptr));
    if (!version || (version->major_version == 0 && version->minor_version < 2)) {
        return {};
    }
    const auto topLevel = topLevelWindow(connection, window);
    if (topLevel == XCB_NONE || !isVisible(connection, window)) {
        return {};
    }
    std::optional<TemporaryRedirection> redirection;
    if (!Pixmap{connection, includeDecorations ? topLevel : window}.nameNearest()) {
        redirection.emplace(connection, topLevel);
        if (!redirection->isIsolated()) {
            return {};
        }
    }
    auto client = readWindow(connection, window);
    if (client.image.isNull() || !includeDecorations) {
        return applyOpacity(connection, window, std::move(client));
    }
    auto frame = window;
    // A broken or changing parent tree must not let us walk into the root.
    for (int depth = 0; depth < 64; ++depth) {
        Reply<xcb_query_tree_reply_t> tree(xcb_query_tree_reply(connection, xcb_query_tree(connection, frame), nullptr));
        if (!tree || frame == tree->root || tree->parent == XCB_NONE) {
            return {};
        }
        if (tree->parent == tree->root) {
            if (frame == window) {
                return applyOpacity(connection, window, std::move(client));
            }
            auto decorated = readWindow(connection, frame);
            if (decorated.image.isNull()) {
                return {};
            }
            decorated.image = decorated.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            // Redirected client and decoration surfaces may be separate. Replace
            // the entire client rectangle, INCLUDING transparent pixels, so the
            // frame's backing store cannot fill the transparent client area.
            QPainter painter(&decorated.image);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.drawImage(client.position - decorated.position, client.image);
            painter.end();
            return applyOpacity(connection, window, std::move(decorated));
        }
        frame = tree->parent;
    }
    return {};
}

} // namespace X11
