/**
 * BSD 3-Clause License
 *
 * Copyright (c) 2025 Victor Moncada
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this
 *    list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its
 *    contributors may be used to endorse or promote products derived from
 *    this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
 * CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
 * OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */


#include "QThreadOpenGLWidget.h"

#include <chrono>
#include <list>
#include <numeric>
#include <QScopedValueRollback>
#include <QOpenGLTexture>
#include <QOpenGLTextureBlitter>
#include <QOpenGLPixelTransferOptions>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <functional>
#include <memory>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <climits>
#include <type_traits>
#include <utility>

#include <QPicture>
#include <QVarLengthArray>
#include <qapplication.h>
#include <qboxlayout.h>
#include <qcolor.h>
#include <qdatetime.h>
#include <qevent.h>
#include <qgraphicsview.h>
#include <qguiapplication.h>
#include <qopenglcontext.h>
#include <qopenglpaintdevice.h>
#include <QOpenGLWidget>
#include <qpaintengine.h>
#include <qpainter.h>
#include <qpainterpath.h>
#include <qpointer.h>
#include <qscreen.h>
#include <qscrollarea.h>
#include <qthread.h>
#include <qwindow.h>
#include <qmutex.h>
#include <QOpenGLFunctions>
#include <QStyle>
#include <QStyleOptionGraphicsItem>
#include <qwaitcondition.h>
#include <QTextDocument>
#include <QOffscreenSurface>
#include <QOpenGLFramebufferObject>


#include "VipPolygon.h"

// Default move copy/construct
#define DEFAULT_MOVE(Type)                                                                                                                                                                             \
	Type(const Type& other) = default;                                                                                                                                                             \
	Type(Type&& other) noexcept = default;                                                                                                                                                         \
	Type& operator=(const Type&) = default;                                                                                                                                                        \
	Type& operator=(Type&&) noexcept = default

// Strongest available function inlining
#if (defined(__GNUC__) && (__GNUC__ >= 4)) || defined(__MINGW32__)
#define ALWAYS_INLINE __attribute__((always_inline)) inline
#elif defined(__GNUC__)
#define ALWAYS_INLINE inline
#elif (defined _MSC_VER) || (defined __INTEL_COMPILER)
#define ALWAYS_INLINE __forceinline
#else
#define ALWAYS_INLINE inline
#endif

// Size in bytes of a CommandBatch
#define COMMAND_SIZE (1024 * 8)

//
// Items stored as paint commands
//

struct TiledPixmapItem
{
	// Tiled pixmap
	QRectF rect;
	QPixmap pixmap;
	QPointF pos;
};
static ALWAYS_INLINE QRectF itemBoundingRect(const TiledPixmapItem& it) noexcept
{
	return it.rect;
}

struct PixmapPlacement
{
	QRectF rect;
	QRectF src;

	bool drawsWholePixmapAtPoint(const QPixmap& pm) const { return rect.size() == src.size() && pm.size() == src.size().toSize() && src.topLeft() == QPointF(0, 0); }

	void draw(QPainter* painter, const QPixmap& pm) const
	{
		if (drawsWholePixmapAtPoint(pm))
			painter->drawPixmap(rect.topLeft(), pm);
		else
			painter->drawPixmap(rect, pm, src);
	}

	QPainter::PixmapFragment fragment(const QPixmap& pm) const
	{
		if (drawsWholePixmapAtPoint(pm)) {
			// The point overload draws the complete pixmap at its logical size.
			const qreal scale = 1 / pm.devicePixelRatio();
			const QPointF halfSize(pm.width() * scale / 2, pm.height() * scale / 2);
			return QPainter::PixmapFragment::create(rect.topLeft() + halfSize, QRectF(pm.rect()), scale, scale);
		}
		return QPainter::PixmapFragment::create(rect.center(), src, rect.width() / src.width(), rect.height() / src.height());
	}

	bool canUseFragment(const QPixmap& pm) const { return !rect.isEmpty() && !src.isEmpty() && QRectF(pm.rect()).contains(src); }
};

struct PixmapItem
{
	QPixmap pixmap;
	PixmapPlacement first;
	QVector<PixmapPlacement> more;

	bool append(const QPixmap& pm, const PixmapPlacement& placement)
	{
		// Bound the work and temporary vertex storage submitted in one draw.
		constexpr int maxFragments = INT_MAX; // 256;
		if (more.size() >= maxFragments - 1 || pixmap.cacheKey() != pm.cacheKey() || pixmap.devicePixelRatio() != pm.devicePixelRatio() || pm.isQBitmap() || !placement.canUseFragment(pm) ||
		    (more.isEmpty() && !first.canUseFragment(pm)))
			return false;
		more.append(placement);
		return true;
	}

	// With nearest filtering the two GL paths can choose different texels
	// at half-texel ties. Only batch exact pixel mappings in that mode.
	static bool mapsTexelsToPixels(const QPainter::PixmapFragment& f, const QTransform& device)
	{
		if (device.m11() * f.scaleX != 1 || device.m22() * f.scaleY != 1)
			return false;
		const QPointF origin = device.map(QPointF(f.x - f.width * f.scaleX / 2, f.y - f.height * f.scaleY / 2));
		return origin.x() == std::floor(origin.x()) && origin.y() == std::floor(origin.y()) && f.sourceLeft == std::floor(f.sourceLeft) && f.sourceTop == std::floor(f.sourceTop);
	}

	bool drawFragments(QPainter* painter, GLint& maxTextureSize) const
	{
		if (painter->paintEngine()->type() != QPaintEngine::OpenGL2 || !painter->paintEngine()->isExtended() || painter->compositionMode() != QPainter::CompositionMode_SourceOver)
			return false;

		// Qt may downscale oversized textures in its fragment path. Preserve
		// the original drawPixmap behavior for those, including source crops.
		if (!maxTextureSize) {
			if (auto* ctx = QOpenGLContext::currentContext())
				ctx->functions()->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
		}
		if (pixmap.width() > maxTextureSize || pixmap.height() > maxTextureSize)
			return false;

		const bool smooth = painter->testRenderHint(QPainter::SmoothPixmapTransform);
		const QTransform device = painter->deviceTransform();
		// Different triangulations can round filtered samples differently
		// along a rotated edge. Keep these on the single-pixmap path.
		if (device.type() > QTransform::TxScale || device.m11() <= 0 || device.m22() <= 0)
			return false;
		QVarLengthArray<QPainter::PixmapFragment, 32> fragments(more.size() + 1);
		for (int i = 0; i < fragments.size(); ++i) {
			const auto& placement = i ? more[i - 1] : first;
			fragments[i] = placement.fragment(pixmap);
			if (!smooth && !mapsTexelsToPixels(fragments[i], device))
				return false;
		}
		painter->drawPixmapFragments(fragments.constData(), int(fragments.size()), pixmap);
		return true;
	}

	void draw(QPainter* painter, bool batch, GLint& maxTextureSize) const
	{
		if (batch && !more.isEmpty() && drawFragments(painter, maxTextureSize))
			return;

		first.draw(painter, pixmap);
		for (const auto& placement : more)
			placement.draw(painter, pixmap);
	}
};

static ALWAYS_INLINE QRectF itemBoundingRect(const PixmapItem& it) noexcept
{
	QRectF bounds = it.first.rect;
	for (const auto& placement : it.more)
		bounds = bounds.united(placement.rect);
	return bounds;
}

struct ImageItem
{
	// QImage item
	QRectF rect;
	QImage image;
	QRectF src;
	Qt::ImageConversionFlags flags;
};
static ALWAYS_INLINE QRectF itemBoundingRect(const ImageItem& it) noexcept
{
	return it.rect;
}

namespace {

// One pool per rendering context. Entries hold no references to CPU frames.
class ImageTextureCache
{
	using Texture = QOpenGLTexture;
	struct Entry
	{
		Texture texture{ Texture::Target2D };
		QSize size;
		QImage::Format format;
		qint64 key = 0;
		quint64 used = 0;
		qint64 bytes() const { return qint64(size.width()) * size.height() * 4; }
	};

	static constexpr qint64 budget = 128 * 1024 * 1024;
	std::list<Entry> entries;
	qint64 allocated = 0;
	quint64 frame = 0;
	GLint maxSize = 0;
	QOpenGLTextureBlitter blitter;

	// Most recently drawn entries are at the front. During a frame, keep
	// distinct images in separate slots even when their dimensions match.
	void evictLast()
	{
		allocated -= entries.back().bytes();
		entries.pop_back();
	}

	Entry* acquire(const QImage& image, qint64 bytes)
	{
		auto slot = entries.end();
		for (auto it = entries.begin(); it != entries.end(); ++it) {
			if (it->size != image.size() || it->format != image.format())
				continue;
			if (it->key && it->key == image.cacheKey() && !image.paintingActive()) {
				slot = it;
				break;
			}
			if (it->used != frame)
				slot = it;
		}
		if (slot == entries.end()) {
			while (allocated + bytes > budget) {
				if (entries.empty() || entries.back().used == frame)
					return nullptr;
				evictLast();
			}
			entries.emplace_front();
			auto& entry = entries.front();
			entry.size = image.size();
			entry.format = image.format();
			auto& texture = entry.texture;
			texture.setFormat(Texture::RGBA8_UNorm);
			texture.setSize(image.width(), image.height());
			texture.setMipLevels(1);
			texture.setAutoMipMapGenerationEnabled(false);
			texture.allocateStorage(Texture::RGBA, Texture::UInt8);
			if (!texture.isStorageAllocated()) {
				entries.pop_front();
				return nullptr;
			}
			texture.setWrapMode(Texture::ClampToEdge);
			allocated += bytes;
		}
		else
			entries.splice(entries.begin(), entries, slot);
		entries.front().used = frame;
		return &entries.front();
	}

	// Nearest sampling can pick a different neighbour when a destination
	// pixel center falls exactly on a texel boundary. For integer-aligned
	// rectangles this happens when the reduced source/target ratio has
	// an even numerator. Delegate ambiguous mappings to Qt.
	static bool nearestAxisIsSafe(qreal start, qreal span, qreal source, qreal length)
	{
		span = std::abs(span);
		if (span == length && start == std::floor(start) && source == std::floor(source))
			return true;
		if (start != std::floor(start) || source != std::floor(source) || span != std::floor(span)
			|| length != std::floor(length) || span < 1 || span > INT_MAX)
			return false;
		const int pixels = int(length);
		return (pixels / std::gcd(pixels, int(span))) % 2 != 0;
	}

	bool blit(QPainter* painter, const ImageItem& item, const QRect& clip, const QRectF& target, qint64 bytes)
	{
		auto* gl = QOpenGLContext::currentContext()->functions();
		if (!maxSize)
			gl->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
		const auto& image = item.image;
		if (image.width() > maxSize || image.height() > maxSize)
			return false;
		gl->glActiveTexture(GL_TEXTURE0);
		if (!blitter.isCreated() && !blitter.create())
			return false;
		auto* slot = acquire(image, bytes);
		if (!slot)
			return false;

		const bool rgba = image.format() == QImage::Format_RGBA8888;
		if (!slot->key || slot->key != image.cacheKey() || image.paintingActive()) {
			QOpenGLPixelTransferOptions options;
			options.setAlignment(4);
			options.setRowLength(int(image.bytesPerLine() / 4));
			slot->texture.setData(rgba ? Texture::RGBA : Texture::BGRA, Texture::UInt8,
					      static_cast<const void*>(image.constBits()), &options);
			slot->key = image.paintingActive() ? 0 : image.cacheKey();
		}
		const auto filter = painter->testRenderHint(QPainter::SmoothPixmapTransform) ? Texture::Linear : Texture::Nearest;
		slot->texture.setMinMagFilters(filter, filter);

		gl->glViewport(0, 0, viewport.width(), viewport.height());
		gl->glEnable(GL_SCISSOR_TEST);
		gl->glScissor(clip.x(), viewport.height() - clip.y() - clip.height(), clip.width(), clip.height());
		gl->glDisable(GL_DEPTH_TEST);
		gl->glDisable(GL_STENCIL_TEST);
		gl->glDisable(GL_CULL_FACE);
		gl->glEnable(GL_BLEND);
		const bool premultiplied = image.format() == QImage::Format_ARGB32_Premultiplied;
		gl->glBlendFuncSeparate(premultiplied ? GL_ONE : GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

		// Uploaded scanline zero is at v=0. Map the bottom of the quad to
		// the bottom of the selected image subrectangle, including crops.
		const QRectF& src = item.src;
		QMatrix3x3 uv;
		uv(0, 0) = src.width() / image.width();
		uv(0, 2) = src.x() / image.width();
		uv(1, 1) = -src.height() / image.height();
		uv(1, 2) = src.bottom() / image.height();
		blitter.bind();
		blitter.setOpacity(float(painter->opacity()));
		blitter.blit(slot->texture.textureId(), QOpenGLTextureBlitter::targetTransform(target, viewport), uv);
		blitter.release();
		gl->glDisable(GL_SCISSOR_TEST);
		gl->glDisable(GL_BLEND);
		return true;
	}

	QRect viewport;

public:
	QPainter* activePainter = nullptr;

	void beginFrame(const QSize& size)
	{
		viewport = QRect(QPoint(), size);
		++frame;
		while (!entries.empty() && frame - entries.back().used > 60)
			evictLast();
	}

	bool draw(QPainter* painter, const ImageItem& item)
	{
		const auto& image = item.image;
		const qint64 bytes = qint64(image.width()) * image.height() * 4;
		if (bytes < 256 * 1024 || bytes > budget || item.flags != Qt::AutoColor
			|| item.rect.isEmpty() || item.src.isEmpty() || !QRectF(image.rect()).contains(item.src)
			|| painter->compositionMode() != QPainter::CompositionMode_SourceOver
			|| image.bytesPerLine() % 4 != 0 || !QOpenGLContext::currentContext()
			|| QOpenGLContext::currentContext()->isOpenGLES())
			return false;
#if Q_BYTE_ORDER != Q_LITTLE_ENDIAN
		if (image.format() != QImage::Format_RGBA8888)
			return false;
#endif
		switch (image.format()) {
			case QImage::Format_ARGB32:
			case QImage::Format_RGB32:
			case QImage::Format_RGBA8888:
				break;
			case QImage::Format_ARGB32_Premultiplied:
				// The blitter scales alpha alone. Premultiplied RGB also
				// needs scaling when painter opacity is below one.
				if (painter->opacity() != 1)
					return false;
				break;
			default:
				return false;
		}

		const QTransform transform = painter->deviceTransform();
		if (transform.type() > QTransform::TxScale || !transform.isInvertible())
			return false;
		const QRectF target(transform.map(item.rect.topLeft()), transform.map(item.rect.bottomRight()));
		if (!painter->testRenderHint(QPainter::SmoothPixmapTransform)
			&& (!nearestAxisIsSafe(target.x(), target.width(), item.src.x(), item.src.width())
				|| !nearestAxisIsSafe(target.y(), target.height(), item.src.y(), item.src.height())))
			return false;
		QRect clip = viewport;
		if (painter->hasClipping()) {
			const QPainterPath path = painter->clipPath();
			if (path.elementCount() != 5)
				return false;
			// A five-element path can also describe a triangle or a bow tie.
			// Accept only a closed rectangle made of axis-aligned segments.
			if (QPointF(path.elementAt(0)) != QPointF(path.elementAt(4)))
				return false;
			for (int i = 1; i < 5; ++i) {
				const auto a = path.elementAt(i - 1);
				const auto b = path.elementAt(i);
				if (!b.isLineTo() || (a.x == b.x) == (a.y == b.y))
					return false;
				if (i >= 2 && (a.x == b.x) == (path.elementAt(i - 2).x == a.x))
					return false;
			}
			// clipPath() can already be rounded to an integer region.
			// Keep the fractional bounds until the GL engine's outward rounding.
			const QRectF bounds = transform.mapRect(painter->clipBoundingRect());
			clip &= bounds.toAlignedRect();
		}
		if (clip.isEmpty())
			return true;
		painter->beginNativePainting();
		const bool drawn = blit(painter, item, clip, target, bytes);
		painter->endNativePainting();
		return drawn;
	}

	bool hasResources() const { return blitter.isCreated() || !entries.empty(); }
	void releaseResources()
	{
		entries.clear();
		allocated = 0;
		if (blitter.isCreated())
			blitter.destroy();
	}
};

// Nested QPaintRecord::play() calls share the current worker's pool only
// when replaying into the same painter. Other devices use Qt's normal path.
thread_local ImageTextureCache* currentImageCache = nullptr;

} // namespace
 
struct TextItem
{
	// QString item
	QString item;
	QPointF pos;
	QFont font;
	QRectF boundingRect;
};

template<class T>
struct StaticVector
{
	// Vector of items (rects, lines, points...)
	// using one static item

	using iterator = const T*;
	using const_iterator = iterator;
	using value_type = T;
	using reference = T&;
	using const_reference = const T&;
	using size_type = qint64;
	using difference_type = qint64;

	T one;
	qint64 count{ 0 };
	QVector<T> vec;

	StaticVector() {}
	StaticVector(const StaticVector&) = delete;
	StaticVector(StaticVector&& other)
	  : one(std::move(other.one))
	  , count(other.count)
	  , vec(other.vec)
	{
		other.count = 0;
	}
	StaticVector(T&& value) noexcept
	  : one(std::move(value))
	  , count(1)
	{
	}
	template<class Iter>
	StaticVector(Iter first, Iter last)
	{
		auto len = std::distance(first, last);
		if (len == 0)
			return;
		if (len == 1) {
			pushBack(*first);
			return;
		}
#if QT_VERSION < QT_VERSION_CHECK(5, 15, 0)
		vec.resize(len);
		std::copy(first, last, vec.begin());
#else
		vec = QVector<T>(first, last);
#endif
		count = (qint64)len;
	}

	ALWAYS_INLINE const T* data() const noexcept { return count == 1 ? &one : vec.data(); }
	ALWAYS_INLINE size_t size() const noexcept { return count; }
	ALWAYS_INLINE const T& back() const noexcept { return count == 1 ? one : vec.back(); }
	ALWAYS_INLINE T& back() noexcept { return count == 1 ? one : vec.back(); }
	ALWAYS_INLINE iterator begin() const noexcept { return data(); }
	ALWAYS_INLINE iterator end() const noexcept { return data() + count; }
	template<class U>
	ALWAYS_INLINE void pushBack(U&& v)
	{
		if (!count) {
			one = std::forward<U>(v);
			count = 1;
			return;
		}
		if (count == 1)
			vec.push_back(std::move(one));
		vec.push_back(std::forward<U>(v));
		++count;
	}

	template<class U>
	void append(const U* values, int n)
	{
		if (n <= 0)
			return;

		if (n == 1) {
			pushBack(*values);
			return;
		}

		const auto oldCount = count;
		const auto newCount = oldCount + n;

		vec.resize(newCount);
		T* dst = vec.data();

		if (oldCount == 1)
			dst[0] = std::move(one);

		std::copy_n(values, n, dst + oldCount);
		count = newCount;
	}
};

template<class T>
using DrawVector = StaticVector<T>;
using LineVector = DrawVector<QLine>;
using LineFVector = DrawVector<QLineF>;
using PointVector = DrawVector<QPoint>;
using PointFVector = DrawVector<QPointF>;
using RectVector = DrawVector<QRect>;
using RectFVector = DrawVector<QRectF>;

using FunctionItem = std::function<void(QPainter*)>;

struct ClipPath
{
	// QPainterPath clipping
	QPainterPath path;
	qint64 operation;
};
struct ClipRegion
{
	// QRegion clipping
	QRegion region;
	qint64 operation;
};

struct ClipRect
{
	// Clip rectangle used for partial or full update
	QRectF rect;
	QBrush brush;
	QColor paletteWindow = Qt::transparent;
	QSize pixels;
	qreal dpr = 1;
	int dpiX = 96, dpiY = 96;
	QPaintRecord::Optimizations options;
	bool capture = false;
	quint64 frameId = 0;
};

template<class T, class U>
ALWAYS_INLINE DrawVector<T> toVector(const U* begin, const U* end)
{
	// Convert range to StaticVector
	return DrawVector<T>(begin, end);
}

//
// Bounding rectangle of common drawing items
//

static ALWAYS_INLINE QRectF itemBoundingRect(const QPointF& it) noexcept
{
	return QRectF(it, QSizeF(1, 1));
}
static ALWAYS_INLINE QRectF itemBoundingRect(const QRectF& it) noexcept
{
	return it;
}
static ALWAYS_INLINE QRectF itemBoundingRect(const QPainterPath& it) noexcept
{
	return it.boundingRect();
}
static ALWAYS_INLINE QRectF itemBoundingRect(const QLineF& it) noexcept
{
	return QRectF(it.p1(), it.p2()).normalized();
}

template<class T>
static ALWAYS_INLINE QRectF itemBoundingRect(const StaticVector<T>& it) noexcept
{
	if (it.count == 1)
		return itemBoundingRect(it.one);
	QRectF r;
	for (const T& v : it)
		r = r.united(itemBoundingRect(v));
	return r;
}
template<class T>
static ALWAYS_INLINE QRectF itemBoundingRect(const T* items, int count) noexcept
{
	QRectF r;
	for (int i = 0; i < count; ++i)
		r = r.united(itemBoundingRect(items[i]));
	return r;
}

static ALWAYS_INLINE QRectF itemBoundingRect(const TextItem& it) noexcept
{
	if (!it.boundingRect.isEmpty())
		return it.boundingRect;
	const QFontMetricsF fm(it.font);
	return const_cast<TextItem&>(it).boundingRect = fm.boundingRect(QRectF(0, 0, QWIDGETSIZE_MAX, QWIDGETSIZE_MAX), Qt::AlignTop | Qt::AlignLeft, it.item).translated(it.pos);
}

//
// Helper functions
//

static bool isAscii(const QString& str)
{
	// Check if string is ascii and not rich
	if (Qt::mightBeRichText(str))
		return false;
	for (QChar c : str)
		if (c.unicode() > 127)
			return false;
	return true;
}

struct CharTable
{
	QRectF rects[128];
};

static const CharTable& charTable(const QFont& f)
{
	static QHash<QFont, CharTable> width;
	auto it = width.find(f);
	if (it == width.end()) {
		QFontMetrics m(f);
		CharTable res;
		for (int i = 0; i < 128; ++i) {
			QRectF w = m.boundingRect(QChar(i));
			res.rects[i] = w.translated(-w.topLeft());
		}
		return width.insert(f, res).value();
	}
	return it.value();
}

static QRectF estimateStringRect(const QString& text, const QFont& f)
{
	// Estimate text bounding rect, only works for non rich ascii text.
	const CharTable& table = charTable(f);
	QRectF res;
	for (QChar c : text) {
		QRectF r = table.rects[c.unicode()];
		res.setWidth(res.width() + r.width());
		if (r.height() > res.height())
			res.setHeight(r.height());
	}
	return res;
}

static ALWAYS_INLINE bool isStraight(const QLineF& line) noexcept
{
	// Check if line is horizontal or vertical
	return line.p1().x() == line.p2().x() || line.p1().y() == line.p2().y();
}
static void drawLinesAliasing(QPainter* p, const QLineF* data, int size)
{
	// Draw lines and remove antialiazing for vertical or horizontal ones
	if (size == 0)
		return;
	auto hint = p->testRenderHint(QPainter::Antialiasing);
	int start = 0;
	bool straight = isStraight(data[0]);
	for (int i = 1; i < size; ++i) {
		bool str = isStraight(data[i]);
		if (str != straight) {
			// draw previous
			p->setRenderHint(QPainter::Antialiasing, !straight);
			p->drawLines(data + start, i - start);
			start = i;
			straight = str;
		}
	}
	// draw last lines
	p->setRenderHint(QPainter::Antialiasing, !straight);
	p->drawLines(data + start, size - start);
	if (straight == hint)
		p->setRenderHint(QPainter::Antialiasing, hint);
}

static ALWAYS_INLINE bool isVectoriel(QPainter* painter) noexcept
{
	// Check if painter draws on a vectoriel engine
	return painter->paintEngine() && (painter->paintEngine()->type() == QPaintEngine::SVG || painter->paintEngine()->type() == QPaintEngine::MacPrinter ||
					  painter->paintEngine()->type() == QPaintEngine::Picture || painter->paintEngine()->type() == QPaintEngine::Pdf
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
					  || painter->paintEngine()->type() == QPaintEngine::PostScript
#endif
					 );
}

class CommandBatch;

// Base class for CommandBatch
struct BaseCommandBatch
{
	BaseCommandBatch* prev;		   // Linked list of CommandBatch
	BaseCommandBatch* next;		   // Linked list of CommandBatch
	std::uint16_t count{ 0 };	   // Number of commands
	std::uint16_t tail{ 0 };	   // Command insertion tail
	std::uint16_t tail_end{ 0 };	   // Command Id insertion tail
	std::atomic<bool> finish{ false }; // Finished (full) command
	BaseCommandBatch() { prev = next = this; }
	virtual ~BaseCommandBatch() noexcept {}
	ALWAYS_INLINE CommandBatch* command() noexcept { return reinterpret_cast<CommandBatch*>(this); }
	ALWAYS_INLINE bool isSeparator() const noexcept { return finish.load(std::memory_order_acquire) && tail == COMMAND_SIZE; }

	ALWAYS_INLINE void erase()
	{
		prev->next = next;
		next->prev = prev;
		next = prev = this;
	}
	ALWAYS_INLINE void insert(BaseCommandBatch* after)
	{
		prev = after;
		next = after->next;
		after->next = next->prev = this;
	}
};

// Structure holding a vector of paint commands.
// The commands themselves are stored from the beginning
// of the internal data. The command ids are stored from
// the tail of the internal data in reverse order.
//
class CommandBatch : public BaseCommandBatch
{
public:
	// Types of paint command
	enum Type
	{
		DrawNone = 0,
		DrawPixmap,
		DrawTiledPixmap,
		DrawImage,
		DrawLinesF,
		DrawPointsF,
		DrawRectsF,
		DrawEllipseF,
		DrawPath,
		DrawOddPolygonF,
		DrawWiddingPolygonF,
		DrawPolylineF,
		DrawTextItem,
		DrawRecord,
		DrawClipRect,
		DrawViewBackground,
		DrawFunction,
		DirtyTransform,
		DirtyBrush,
		DirtyBrushOrigin,
		DirtyBackground,
		DirtyBackgroundMode,
		DirtyClipPath,
		DirtyClipRegion,
		DirtyCompositionMode,
		DirtyFont,
		DirtyClipEnabled,
		DirtyPen,
		DirtyHints,
		DirtyOpacity
	};

	struct Entry
	{
		// Entry in the command vector
		int cmd{ 0 };		// Command id
		int cmd_tail{ 0 };	// tail position for the command id
		void* value{ nullptr }; // Actual command value (PixmapItem, QPainterPath, QBrush ...)
		ALWAYS_INLINE int commandType() const noexcept { return cmd; }
	};

	// Raw buffer of commands.
	// Command values (PixmapItem, QPainterPath, QBrush ...)
	// start at the head of the buffer.
	// Command ids start at the tail in reverse order.
	alignas(std::max_align_t) char data[COMMAND_SIZE - sizeof(BaseCommandBatch)];

	static int bytes(int cmd) noexcept
	{
		// Returns the command value size in bytes
		switch (cmd) {
			case DrawPixmap:
				return sizeof(PixmapItem);
			case DrawClipRect:
			case DrawViewBackground:
				return sizeof(ClipRect);
			case DrawTiledPixmap:
				return sizeof(TiledPixmapItem);
			case DrawImage:
				return sizeof(ImageItem);
			case DrawLinesF:
				return sizeof(LineFVector);
			case DrawRectsF:
				return sizeof(RectFVector);
			case DrawEllipseF:
				return sizeof(QRectF);
			case DrawPath:
				return sizeof(QPainterPath);
			case DrawRecord:
				return sizeof(QPaintRecord);
			case DrawFunction:
				return sizeof(FunctionItem);
			case DirtyTransform:
				return sizeof(QTransform);
			case DirtyBrush:
				return sizeof(QBrush);
			case DirtyBrushOrigin:
				return sizeof(QPointF);
			case DirtyBackground:
				return sizeof(QBrush);
			case DirtyBackgroundMode:
				return 8;
			case DirtyClipPath:
				return sizeof(ClipPath);
			case DirtyClipRegion:
				return sizeof(ClipRegion);
			case DirtyCompositionMode:
				return 8;
			case DirtyFont:
				return sizeof(QFont);
			case DirtyClipEnabled:
				return 8;
			case DirtyPen:
				return sizeof(QPen);
			case DirtyHints:
				return 8;
			case DirtyOpacity:
				return 8;
			case DrawPolylineF:
			case DrawWiddingPolygonF:
			case DrawOddPolygonF:
			case DrawPointsF:
				return sizeof(PointFVector);
			case DrawTextItem:
				return sizeof(TextItem);
			default:
				return 0;
		}
	}
	static QRectF boundingRect(const Entry& e) noexcept
	{
		// Returns the command bounding rect, if any
		switch (e.cmd) {
			case DrawPixmap:
				return itemBoundingRect(*static_cast<PixmapItem*>(e.value));
			case DrawTiledPixmap:
				return itemBoundingRect(*static_cast<TiledPixmapItem*>(e.value));
			case DrawImage:
				return itemBoundingRect(*static_cast<ImageItem*>(e.value));
			case DrawLinesF:
				return itemBoundingRect(*static_cast<LineFVector*>(e.value));
			case DrawRectsF:
				return itemBoundingRect(*static_cast<RectFVector*>(e.value));
			case DrawEllipseF:
				return itemBoundingRect(*static_cast<QRectF*>(e.value));
			case DrawPath:
				return itemBoundingRect(*static_cast<QPainterPath*>(e.value));
			case DrawRecord:
				return static_cast<QPaintRecord*>(e.value)->estimateBoundingRect();
			case DrawPolylineF:
			case DrawWiddingPolygonF:
			case DrawOddPolygonF:
			case DrawPointsF:
				return itemBoundingRect(*static_cast<PointFVector*>(e.value));
			case DrawTextItem:
				return itemBoundingRect(*static_cast<TextItem*>(e.value));
			default:
				return QRectF();
		}
	}

	ALWAYS_INLINE Entry next(const Entry& current) const noexcept
	{
		// Next command
		int next_cmd = data[current.cmd_tail - 1];
		if (next_cmd == 0)
			return Entry{ 0, 0, nullptr };
		char* next = (char*)current.value + bytes(current.cmd);
		return Entry{ next_cmd, current.cmd_tail - 1, next };
	}
	ALWAYS_INLINE Entry begin() const noexcept
	{
		// First command
		int next_cmd = data[sizeof(data) - 1];
		if (next_cmd == 0)
			return Entry{ 0, 0, nullptr };
		return Entry{ next_cmd, sizeof(data) - 1, const_cast<char*>(data) };
	}

	ALWAYS_INLINE Entry back() const noexcept
	{
		// Returns the last command
		return Entry{ data[tail_end + 1], tail_end + 1, const_cast<char*>(data + tail - bytes(data[tail_end + 1])) };
	}

	ALWAYS_INLINE int backType() const noexcept
	{
		// Returns the last command type
		return data[tail_end + 1];
	}

	void destroy(Entry e)
	{
		// Destroy a command
		switch (e.cmd) {
			case DrawPixmap:
				static_cast<PixmapItem*>(e.value)->~PixmapItem();
				break;
			case DrawTiledPixmap:
				static_cast<TiledPixmapItem*>(e.value)->~TiledPixmapItem();
				break;
			case DrawImage:
				static_cast<ImageItem*>(e.value)->~ImageItem();
				break;
			case DrawLinesF:
				static_cast<LineFVector*>(e.value)->~LineFVector();
				break;
			case DrawRectsF:
				static_cast<RectFVector*>(e.value)->~RectFVector();
				break;
			case DrawPath:
				static_cast<QPainterPath*>(e.value)->~QPainterPath();
				break;
			case DrawClipRect:
			case DrawViewBackground:
				static_cast<ClipRect*>(e.value)->~ClipRect();
				break;
			case DrawRecord:
				static_cast<QPaintRecord*>(e.value)->~QPaintRecord();
				break;
			case DrawFunction:
				static_cast<FunctionItem*>(e.value)->~FunctionItem();
				break;
			case DirtyTransform:
				static_cast<QTransform*>(e.value)->~QTransform();
				break;
			case DirtyBackground:
			case DirtyBrush:
				static_cast<QBrush*>(e.value)->~QBrush();
				break;
			case DirtyClipPath:
				static_cast<ClipPath*>(e.value)->~ClipPath();
				break;
			case DirtyClipRegion:
				static_cast<ClipRegion*>(e.value)->~ClipRegion();
				break;
			case DirtyFont:
				static_cast<QFont*>(e.value)->~QFont();
				break;
			case DirtyPen:
				static_cast<QPen*>(e.value)->~QPen();
				break;
			case DrawPolylineF:
			case DrawWiddingPolygonF:
			case DrawOddPolygonF:
			case DrawPointsF:
				static_cast<PointFVector*>(e.value)->~PointFVector();
				break;
			case DrawTextItem:
				static_cast<TextItem*>(e.value)->~TextItem();
				break;
			default:
				break;
		}
	}

	static ALWAYS_INLINE bool removeAntialiazing(QPainter* p) noexcept
	{
		// Check if we can remove antialiazing when drawing lines and rectangles
		const QTransform& tr = p->transform();
		const QPen& pen = p->pen();
		if (tr.isRotating())
			return false;
		if (pen.isCosmetic())
			return true;
		if (tr.isScaling())
			return false;
		return pen.widthF() == 1.;
	}

	CommandBatch() noexcept
	{
		tail_end = sizeof(data) - 1;
		data[tail_end] = 0;
	}

	virtual ~CommandBatch() noexcept
	{
		// Destroy all commands
		Entry e = begin();
		int destroyed = 0;
		while (e.value) {
			destroy(e);
			e = next(e);
			++destroyed;
		}
		Q_ASSERT(destroyed == count);
	}

	template<class T>
	ALWAYS_INLINE bool pushBack(int cmd, T&& value)
	{
		// Append a command
		using value_type = typename std::decay<T>::type;
		static constexpr std::uint16_t val_size = static_cast<std::uint16_t>(sizeof(value_type));
		static_assert(val_size >= 8, "");

		if (tail + val_size > tail_end - 1) {
			// The queue seals this batch when it links its successor.
			// Returns false if no more room
			return false;
		}

		new (data + tail) value_type(std::forward<T>(value));
		tail += val_size;
		data[tail_end--] = cmd;
		data[tail_end] = 0;
		++count;
		return true;
	}

	QRectF boundingRect() const
	{
		// Returns the command batch bounding rectangle
		if (isSeparator())
			return QRectF();

		QRectF res;
		Entry e = begin();
		while (e.value) {
			res = res.united(boundingRect(e));
			e = next(e);
		}
		return res;
	}

	QRectF estimateBoundingRect() const
	{
		// Returns the command batch bounding rectangle estimation.
		// Faster version of boundingRect(), where rich or non ascii
		// text items are ignored.

		if (isSeparator())
			return QRectF();

		QRectF res;
		Entry e = begin();
		while (e.value) {
			if (e.cmd == DrawTextItem) {
				const TextItem& it = *static_cast<TextItem*>(e.value);
				if (isAscii(it.item))
					res = res.united(estimateStringRect(it.item, it.font).translated(it.pos));
			}
			else
				res = res.united(boundingRect(e));
			e = next(e);
		}
		return res;
	}

	static ALWAYS_INLINE qint64 read64(void* p, int offset) noexcept { return *reinterpret_cast<qint64*>((char*)p + offset); }

	quint64 apply(QPainter* p, QPaintRecord::Optimizations opt, const QTransform& worldMatrix = QTransform(), QThreadOpenGLWidget* widget = nullptr, bool drawBackground = true) const
	{
		// Apply recorded commands on given QPainter,
		// using provided optimizations and starting world transform.
		quint64 ret = 0;

		if (isSeparator())
			return ret;

		const bool vectoriel = isVectoriel(p);
		GLint maxTextureSize = 0;

		Entry e = begin();
		while (e.value) {
			switch (e.cmd) {

				case DrawClipRect:
				case DrawViewBackground: {
					ClipRect& r = *static_cast<ClipRect*>(e.value);
					if (!r.rect.isEmpty() && drawBackground) {
						p->setClipRect(r.rect);
						p->fillRect(r.rect, r.brush);
					}
					// call paintGL() after the background rectangle, and only once
					if (widget) {
						p->beginNativePainting();
						widget->paintGL();
						p->endNativePainting();
						widget = nullptr;
					}
				} break;
				case DrawRecord: {
					QPaintRecord& pic = *static_cast<QPaintRecord*>(e.value);
					pic.play(p, opt);
				} break;
				case DrawFunction: {
					FunctionItem& fun = *static_cast<FunctionItem*>(e.value);
					fun(p);
				} break;
				case DrawTiledPixmap: {
					const TiledPixmapItem& pix = *static_cast<TiledPixmapItem*>(e.value);
					p->drawTiledPixmap(pix.rect, pix.pixmap, pix.pos);
				} break;
				case DrawPixmap: {
					static_cast<const PixmapItem*>(e.value)->draw(p, opt.testFlag(QPaintRecord::BatchCommands), maxTextureSize);
				} break;
				case DrawImage: {
					const ImageItem& item = *static_cast<ImageItem*>(e.value);
					if (!currentImageCache || currentImageCache->activePainter != p || !currentImageCache->draw(p, item))
						p->drawImage(item.rect, item.image, item.src, item.flags);
				} break;
				case DrawLinesF: {
					const LineFVector& vec = *static_cast<LineFVector*>(e.value);
					if ((opt & QPaintRecord::StraightLineAliasing) && removeAntialiazing(p))
						drawLinesAliasing(p, vec.data(), (int)vec.size());
					else
						p->drawLines(vec.data(), (int)vec.size());

				} break;
				case DrawPointsF: {
					const PointFVector& vec = *static_cast<PointFVector*>(e.value);
					p->drawPoints(vec.data(), (int)vec.size());
				} break;
				case DrawRectsF: {
					const RectFVector& vec = *static_cast<RectFVector*>(e.value);
					if ((opt & QPaintRecord::StraightLineAliasing) && removeAntialiazing(p)) {
						auto hint = p->testRenderHint(QPainter::Antialiasing);
						if (hint)
							p->setRenderHint(QPainter::Antialiasing, false);
						p->drawRects(vec.data(), (int)vec.size());
						if (hint)
							p->setRenderHint(QPainter::Antialiasing, true);
					}
					else {
						// auto mode = p->compositionMode();
						// TEST: This commented line is necessary for on going opengl backend for qwidget
						// p->setCompositionMode(QPainter::CompositionMode_SourceOver);
						p->drawRects(vec.data(), (int)vec.size());
					}
				} break;
				case DrawEllipseF:
					p->drawEllipse(*static_cast<QRectF*>(e.value));
					break;
				case DrawPath:
					p->drawPath(*static_cast<QPainterPath*>(e.value));
					break;
				case DrawOddPolygonF: {
					const PointFVector& vec = *static_cast<PointFVector*>(e.value);
					p->drawPolygon(vec.data(), (int)vec.size());
				} break;
				case DrawWiddingPolygonF: {
					const PointFVector& vec = *static_cast<PointFVector*>(e.value);
					p->drawPolygon(vec.data(), (int)vec.size(), Qt::WindingFill);
				} break;
				case DrawPolylineF: {
					const PointFVector& vec = *static_cast<PointFVector*>(e.value);
					p->drawPolyline(vec.data(), (int)vec.size());
				} break;
				case DirtyTransform:
					p->setTransform(*static_cast<QTransform*>(e.value) * worldMatrix);
					break;
				case DirtyBrush:
					p->setBrush(*static_cast<QBrush*>(e.value));
					break;
				case DirtyBrushOrigin:
					p->setBrushOrigin(*static_cast<QPointF*>(e.value));
					break;
				case DirtyBackground:
					p->setBackground(*static_cast<QBrush*>(e.value));
					break;
				case DirtyBackgroundMode:
					p->setBackgroundMode((Qt::BGMode) * static_cast<qint64*>(e.value));
					break;
				case DirtyClipPath: {
					const ClipPath* clip = static_cast<ClipPath*>(e.value);
					QRectF rect;
					if (clip->operation == Qt::ReplaceClip && vipIsRect(clip->path.toFillPolygon(), &rect))
						// Use if possible a (way faster) clipping rect
						p->setClipRect(rect);
					else
						p->setClipPath(clip->path, (Qt::ClipOperation)clip->operation);
				} break;
				case DirtyClipRegion:
					p->setClipRegion(static_cast<ClipRegion*>(e.value)->region, (Qt::ClipOperation) static_cast<ClipRegion*>(e.value)->operation);
					break;
				case DirtyCompositionMode:
					p->setCompositionMode((QPainter::CompositionMode) * static_cast<qint64*>(e.value));
					break;
				case DirtyFont:
					p->setFont(*static_cast<QFont*>(e.value));
					break;
				case DirtyClipEnabled:
					p->setClipping((bool)*static_cast<qint64*>(e.value));
					break;
				case DirtyPen:
					p->setPen(*static_cast<QPen*>(e.value));
					break;
				case DirtyHints: {
					QPainter::RenderHints hints = (QPainter::RenderHints) static_cast<QPainter::RenderHints::Int>(*static_cast<qint64*>(e.value));
					p->setRenderHints(hints, true);
					p->setRenderHints(~hints, false);
				} break;
				case DirtyOpacity:
					p->setOpacity(*static_cast<double*>(e.value));
					break;
				case DrawTextItem: {
					const TextItem& item = *static_cast<TextItem*>(e.value);
					const QTransform& tr = p->transform();
					const QFont f = item.font;
					if (f != p->font())
						p->setFont(f);

					if ((opt & QPaintRecord::SmallTextAsLine) && !vectoriel) {

						// Render text as lines
						QLineF line;
						const QFontMetricsF fm(f);
						QRectF text_rect = itemBoundingRect(item);
						QPointF top = tr.map(text_rect.topLeft());
						QPointF bottom = tr.map(text_rect.bottomLeft());
						double pr = (top - bottom).manhattanLength();
						if (pr < 5) {
							// draw lines instead
							line = (QLineF(text_rect.topLeft(), text_rect.topRight()));
							if ((opt & QPaintRecord::StraightLineAliasing) && removeAntialiazing(p))
								drawLinesAliasing(p, &line, 1);
							else
								p->drawLine(line);
							break;
						}
					}
					p->drawText(item.pos, item.item);
				} break;
				default:
					--ret;
					break;
			}
			++ret;
			e = next(e);
		}
		return ret;
	}
};

#ifdef DEBUG_PAINT_GL_WIDGET
static std::atomic<qint64> cmd_count{ 0 };
static qint64 cmd_time = 0;
#endif

static ALWAYS_INLINE CommandBatch* makeCommand()
{
	// Allocate/construct a CommandBatch
#ifdef DEBUG_PAINT_GL_WIDGET
	++cmd_count;
#endif
	return new CommandBatch();
}
static ALWAYS_INLINE BaseCommandBatch* makeSeparator()
{
	// Create a separator used to separate commands
	// between multiple paintEvent().
#ifdef DEBUG_PAINT_GL_WIDGET
	++cmd_count;
#endif
	BaseCommandBatch* r = new BaseCommandBatch();
	r->tail = COMMAND_SIZE;
	r->finish = true;
	return r;
}
static ALWAYS_INLINE void destroyCommand(BaseCommandBatch* c)
{
	// Destroy a BaseCommandBatch
#ifdef DEBUG_PAINT_GL_WIDGET
	--cmd_count;
	qint64 time = QDateTime::currentMSecsSinceEpoch();
	if (time - cmd_time > 1000) {
		cmd_time = time;
		printf("CommandBatch count: %i\n", (int)cmd_count.load());
	}
#endif
	delete c;
}

// RenderingThread safe FIFO of CommandBatch
class CommandQueue
{
	BaseCommandBatch end; // end node for the linked list of BaseCommandBatch
	// std::atomic<int> count{ 0 }; // total number of commands
	std::atomic<int> rectsDirty{ 1 };
	QRectF bRect; // exact bounding rectangle
	QRectF eRect; // estimated bounding rectangle
	QMutex lock;  // mutex
	// Only the live rendering queue has a waiting consumer.
	QWaitCondition* const workReady;
	bool stopped = false;

	template<class T>
	bool emplaceBackSlow(int type, T&& cmd)
	{
		CommandBatch* c = makeCommand();
		c->pushBack(type, std::forward<T>(cmd));
		std::lock_guard<QMutex> ll(lock);
		if (end.prev != &end)
			end.prev->finish = true;
		c->insert(end.prev);
		if (workReady)
			workReady->wakeOne();
		//++count;
		return true;
	}

	ALWAYS_INLINE void invalidateRects() noexcept { rectsDirty.store(1); }

	// Caller must hold lock.
	ALWAYS_INLINE void refreshRectCacheIfNeeded() noexcept
	{
		if (rectsDirty.exchange(0))
			bRect = eRect = QRectF();
	}

public:
	explicit CommandQueue(QWaitCondition* ready = nullptr) noexcept
	  : workReady(ready)
	{
	}
	ALWAYS_INLINE ~CommandQueue() noexcept { clear(); }
	// ALWAYS_INLINE int size() const noexcept { return count.load(std::memory_order_relaxed); }
	ALWAYS_INLINE bool empty() const noexcept { return end.next == &end; }
	ALWAYS_INLINE CommandBatch* getLast() noexcept { return end.prev->command(); }
	ALWAYS_INLINE int lastCount() noexcept { return (int)getLast()->count; }
	ALWAYS_INLINE auto back() noexcept { return getLast()->back(); }
	ALWAYS_INLINE auto backType() noexcept { return getLast()->backType(); }

	bool appendPixmap(const QPixmap& pm, const PixmapPlacement& placement)
	{
		if (lastCount() == 0 || backType() != CommandBatch::DrawPixmap)
			return false;
		auto* item = static_cast<PixmapItem*>(back().value);
		if (!item->append(pm, placement))
			return false;
		invalidateRects();
		return true;
	}

	void clear()
	{
		// Destroy all BaseCommandBatch
		// and reset internal state
		std::lock_guard<QMutex> ll(lock);
		invalidateRects();
		BaseCommandBatch* first = end.next;
		while (first != &end) {
			BaseCommandBatch* next = first->next;
			destroyCommand(first);
			first = next;
		}
		end.next = end.prev = &end;
		// count = 0;
	}

	template<class T>
	ALWAYS_INLINE bool emplaceBack(int type, T&& cmd)
	{
		// Push back a command.
		// Returns true if a CommandBatch allocation was required,
		// false otherwise.
		invalidateRects();
		if (end.prev != &end) {
			if (end.prev->command()->pushBack(type, std::forward<T>(cmd))) {
				// count.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
		}
		return emplaceBackSlow(type, std::forward<T>(cmd));
	}

	void addSeparator()
	{
		// Add a separator (end of drawing) and a new empty command
		auto* s = makeSeparator();
		auto* c = makeCommand();
		std::lock_guard<QMutex> ll(lock);
		if (end.prev != &end)
			end.prev->finish = true;
		s->insert(end.prev);
		c->insert(end.prev);
		if (workReady)
			workReady->wakeOne();
	}

	int popFrontUntilSeparator()
	{
		// Remove all front commands until the last separator.
		// If the last batch of commands is unfinished, go back
		// of one additional separator.
		// Partial updates (starting with DrawClipRect) are not removed.

		BaseCommandBatch* first = nullptr;
		BaseCommandBatch* last_sep = nullptr;
		{
			std::lock_guard<QMutex> ll(lock);
			first = end.next;

			// An unfinished head is still owned by the producer.
			// Do not inspect its command storage.
			if (first == &end || !first->finish.load(std::memory_order_acquire))
				return 0;

			// A separator is a BaseCommandBatch, not a CommandBatch.
			// Make sure the remaining part does not have a clipping rect
			// as partial updates should not be removed
			if (!first->isSeparator() && first->command()->begin().cmd == CommandBatch::DrawClipRect)
				return 0;

			BaseCommandBatch* c = end.prev;
			while (c != &end) {
				if (c->isSeparator()) {
					last_sep = c;
					break;
				}
				c = c->prev;
			}

			// no last separator
			if (!last_sep) {
				return 0;
			}

			// After last sep, there is an unfinished command
			if (last_sep->next == end.prev && !last_sep->next->finish) {
				// Find previous separator
				c = last_sep->prev;
				last_sep = nullptr;
				while (c != &end) {
					if (c->isSeparator()) {
						last_sep = c;
						break;
					}
					c = c->prev;
				}
				if (!last_sep)
					return 0;
			}

			end.next = last_sep->next;
			last_sep->next->prev = &end;
		}
		invalidateRects();

		int res = 0;
		// Remove everything until last_sep
		BaseCommandBatch* c = first;
		while (c != last_sep) {
			BaseCommandBatch* next = c->next;
			// count -= (int)c->count;
			destroyCommand(c);
			c = next;
			++res;
		}
		destroyCommand(last_sep);
		return res + 1;
	}

	// One consumer. A producer-owned tail is present even between frames.
	BaseCommandBatch* waitPop(const std::atomic<bool>* interrupt = nullptr, bool atFrameStart = false)
	{
		std::unique_lock<QMutex> guard(lock);
		while (!stopped && !(interrupt && interrupt->load(std::memory_order_acquire))) {
			if (end.next != &end && end.next->finish.load(std::memory_order_acquire)) {
				if (atFrameStart) {
					// Prune after waking, when we can see all queued frames.
					guard.unlock();
					popFrontUntilSeparator();
					guard.lock();
					atFrameStart = false;
					continue;
				}
				invalidateRects();
				auto* batch = end.next;
				batch->erase();
				return batch;
			}
			workReady->wait(&lock);
		}
		return nullptr;
	}

	void interruptSurface(std::atomic<bool>& flag)
	{
		std::lock_guard<QMutex> guard(lock);
		flag.store(true, std::memory_order_release);
		workReady->wakeOne();
	}

	void stopConsumer()
	{
		std::lock_guard<QMutex> guard(lock);
		stopped = true;
		workReady->wakeOne();
	}

	void apply(QPainter* p, QPaintRecord::Optimizations opt, const QTransform& worldMatrix)
	{
		// Apply commands
		std::lock_guard<QMutex> ll(lock);
		BaseCommandBatch* c = end.next;
		while (c != &end) {
			c->command()->apply(p, opt, worldMatrix);
			c = c->next;
		}
	}

	QRectF boundingRect()
	{
		// Full commands bounding rectangle
		QRectF rect;
		std::lock_guard<QMutex> ll(lock);
		refreshRectCacheIfNeeded();

		if (!bRect.isEmpty())
			return bRect;
		BaseCommandBatch* c = end.next;
		while (c != &end) {
			rect = rect.united(c->command()->boundingRect());
			c = c->next;
		}
		return bRect = rect;
	}

	QRectF estimateBoundingRect()
	{
		// Full commands bounding rectangle estimation
		QRectF rect;
		std::lock_guard<QMutex> ll(lock);
		refreshRectCacheIfNeeded();

		if (!bRect.isEmpty())
			return bRect;
		if (!eRect.isEmpty())
			return eRect;
		BaseCommandBatch* c = end.next;
		while (c != &end) {
			rect = rect.united(c->command()->estimateBoundingRect());
			c = c->next;
		}
		return eRect = rect;
	}
};

// QPaintEngine class that records painting commands
// in a CommandQueue.
template<class Device>
struct PicturePaintEngine : public QPaintEngine
{
	// Device must provide emplaceBack(), count(), back()
	QPaintEngine::Type d_type;
	QPaintRecord::Optimizations d_optimizations{ QPaintRecord::BatchCommands };
	QRectF d_device_rect; // If valid, used to discard paint commands that are outside the rectangle.
	QTransform d_last_tr;
	Device* d_device;
	bool d_enable{ true };
	std::function<void(bool, QPaintEngine*)> d_begin_end;

public:
	PicturePaintEngine(Device* dev, QPaintEngine::Type type = QPaintEngine::Windows)
	  : QPaintEngine(QPaintEngine::AllFeatures)
	  , d_type(type)
	  , d_device(dev)
	{
	}

	template<class Item>
	bool discard_impl(const Item& it) const noexcept
	{
		QRectF r = itemBoundingRect(it);
		QRectF first(d_last_tr.map(r.topLeft()), d_last_tr.map(r.bottomRight()));
		QRectF second(d_last_tr.map(r.bottomLeft()), d_last_tr.map(r.topRight()));
		return !first.united(second).intersects(d_device_rect);
	}
	template<class Item>
	bool discard_impl(const Item* items, int count) const noexcept
	{
		QRectF r = itemBoundingRect(items, count);
		QRectF first(d_last_tr.map(r.topLeft()), d_last_tr.map(r.bottomRight()));
		QRectF second(d_last_tr.map(r.bottomLeft()), d_last_tr.map(r.topRight()));
		return !first.united(second).intersects(d_device_rect);
	}
	template<class Item>
	ALWAYS_INLINE bool discard(const Item& it) const noexcept
	{
		// Check if given item can be discarded based on its bounding rectangle
		// and the device rectangle
		if (std::is_same<TextItem, Item>::value || d_device_rect.isEmpty())
			return false;
		return discard_impl(it);
	}
	template<class Item>
	ALWAYS_INLINE bool discard(const Item* items, int count) const noexcept
	{
		// Check if given items can be discarded based on its bounding rectangle
		// and the device rectangle
		if (std::is_same<TextItem, Item>::value || d_device_rect.isEmpty())
			return false;
		return discard_impl(items, count);
	}
	ALWAYS_INLINE bool discard(const TextItem& it) const noexcept
	{
		// Check if given TextItem can be discarded based on its bounding rectangle
		// and the device rectangle. Only work for ascii and non rich text.
		if (d_device_rect.isEmpty())
			return false;
		if (QThread::currentThread() == qApp->thread() && isAscii(it.item)) {
			return discard_impl(estimateStringRect(it.item, it.font).translated(it.pos));
		}
		return false;
	}
	ALWAYS_INLINE bool discard(const QPaintRecord& it) const noexcept
	{
		if (d_device_rect.isEmpty())
			return false;
		QRectF r = (d_optimizations & QPaintRecord::ExtractBoundingRect) ? it.estimateBoundingRect() : it.boundingRect();
		return discard_impl(r);
	}
	ALWAYS_INLINE bool batchCommands() const noexcept { return (d_optimizations & QPaintRecord::BatchCommands); }

	virtual bool begin(QPaintDevice* pdev)
	{
		if (d_begin_end)
			d_begin_end(true, this);
		return true;
	}
	virtual bool end()
	{
		if (d_begin_end)
			d_begin_end(false, this);
		return true;
	}
	virtual void drawEllipse(const QRectF& rect)
	{
		if (d_enable && !discard(rect))
			d_device->emplaceBack(CommandBatch::DrawEllipseF, rect);
	}
	virtual void drawEllipse(const QRect& rect)
	{
		QRectF r = rect;
		if (d_enable && !discard(r))
			d_device->emplaceBack(CommandBatch::DrawEllipseF, r);
	}
	virtual void drawImage(const QRectF& rectangle, const QImage& image, const QRectF& sr, Qt::ImageConversionFlags flags = Qt::AutoColor)
	{
		if (!d_enable || discard(rectangle))
			return;
		d_device->emplaceBack(CommandBatch::DrawImage, ImageItem{ rectangle, image, sr, flags });
	}

	virtual void drawLines(const QLineF* lines, int lineCount)
	{
		if (!d_enable || discard(lines, lineCount))
			return;
		if (batchCommands() && d_device->count() > 0 && d_device->backType() == CommandBatch::DrawLinesF) {
			auto e = d_device->back();
			LineFVector& vec = *static_cast<LineFVector*>(e.value);
			vec.append(lines, lineCount);
			return;
		}
		d_device->emplaceBack(CommandBatch::DrawLinesF, toVector<QLineF>(lines, lines + lineCount));
	}
	virtual void drawLines(const QLine* lines, int lineCount)
	{
		if (!d_enable || discard(lines, lineCount))
			return;
		if (batchCommands() && d_device->count() > 0 && d_device->backType() == CommandBatch::DrawLinesF) {
			LineFVector& vec = *static_cast<LineFVector*>(d_device->back().value);
			vec.append(lines, lineCount);
			return;
		}
		d_device->emplaceBack(CommandBatch::DrawLinesF, toVector<QLineF>(lines, lines + lineCount));
	}
	virtual void drawPath(const QPainterPath& path)
	{
		if (d_enable && !discard(path))
			d_device->emplaceBack(CommandBatch::DrawPath, path);
	}
	virtual void drawPixmap(const QRectF& r, const QPixmap& pm, const QRectF& sr)
	{
		if (!d_enable || discard(r))
			return;
		const PixmapPlacement placement{ r, sr };
		if (batchCommands() && d_device->commands.appendPixmap(pm, placement))
			return;
		d_device->emplaceBack(CommandBatch::DrawPixmap, PixmapItem{ pm, placement, {} });
	}
	virtual void drawPoints(const QPointF* points, int pointCount)
	{
		if (!d_enable || discard(points, pointCount))
			return;
		if (batchCommands() && d_device->count() > 0 && d_device->backType() == CommandBatch::DrawPointsF) {
			PointFVector& vec = *static_cast<PointFVector*>(d_device->back().value);
			vec.append(points, pointCount);
			return;
		}
		d_device->emplaceBack(CommandBatch::DrawPointsF, toVector<QPointF>(points, points + pointCount));
	}
	virtual void drawPoints(const QPoint* points, int pointCount)
	{
		if (!d_enable || discard(points, pointCount))
			return;
		if (batchCommands() && d_device->count() > 0 && d_device->backType() == CommandBatch::DrawPointsF) {
			PointFVector& vec = *static_cast<PointFVector*>(d_device->back().value);
			vec.append(points, pointCount);
			return;
		}
		d_device->emplaceBack(CommandBatch::DrawPointsF, toVector<QPointF>(points, points + pointCount));
	}
	virtual void drawPolygon(const QPointF* points, int pointCount, QPaintEngine::PolygonDrawMode mode)
	{
		if (!d_enable || discard(points, pointCount))
			return;
		auto pts = toVector<QPointF>(points, points + pointCount);
		switch (mode) {
			case QPaintEngine::OddEvenMode:
			case QPaintEngine::ConvexMode:
				d_device->emplaceBack(CommandBatch::DrawOddPolygonF, std::move(pts));
				break;
			case QPaintEngine::WindingMode:
				d_device->emplaceBack(CommandBatch::DrawWiddingPolygonF, std::move(pts));
				break;
			case QPaintEngine::PolylineMode:
				d_device->emplaceBack(CommandBatch::DrawPolylineF, std::move(pts));
				break;
		}
	}
	virtual void drawPolygon(const QPoint* points, int pointCount, QPaintEngine::PolygonDrawMode mode)
	{
		if (!d_enable || discard(points, pointCount))
			return;
		auto pts = toVector<QPointF>(points, points + pointCount);
		switch (mode) {
			case QPaintEngine::OddEvenMode:
			case QPaintEngine::ConvexMode:
				d_device->emplaceBack(CommandBatch::DrawOddPolygonF, std::move(pts));
				break;
			case QPaintEngine::WindingMode:
				d_device->emplaceBack(CommandBatch::DrawWiddingPolygonF, std::move(pts));
				break;
			case QPaintEngine::PolylineMode:
				d_device->emplaceBack(CommandBatch::DrawPolylineF, std::move(pts));
				break;
		}
	}
	virtual void drawRects(const QRectF* rects, int rectCount)
	{
		if (!d_enable || discard(rects, rectCount))
			return;
		if (batchCommands() && d_device->count() > 0 && d_device->backType() == CommandBatch::DrawRectsF) {
			RectFVector& vec = *static_cast<RectFVector*>(d_device->back().value);
			vec.append(rects, rectCount);
			return;
		}
		d_device->emplaceBack(CommandBatch::DrawRectsF, toVector<QRectF>(rects, rects + rectCount));
	}
	virtual void drawRects(const QRect* rects, int rectCount)
	{
		if (!d_enable || discard(rects, rectCount))
			return;
		if (batchCommands() && d_device->count() > 0 && d_device->backType() == CommandBatch::DrawRectsF) {
			RectFVector& vec = *static_cast<RectFVector*>(d_device->back().value);
			vec.append(rects, rectCount);
			return;
		}
		d_device->emplaceBack(CommandBatch::DrawRectsF, toVector<QRectF>(rects, rects + rectCount));
	}
	virtual void drawTextItem(const QPointF& p, const QTextItem& textItem)
	{
		if (!d_enable)
			return;
		TextItem item{ textItem.text(), p, textItem.font() };
		if (discard(item))
			return;
		d_device->emplaceBack(CommandBatch::DrawTextItem, std::move(item));
	}
	virtual void drawTiledPixmap(const QRectF& rect, const QPixmap& pixmap, const QPointF& p)
	{
		if (!d_enable)
			return;
		if (!discard(rect))
			d_device->emplaceBack(CommandBatch::DrawTiledPixmap, TiledPixmapItem{ rect, pixmap, p });
	}
	virtual void updateState(const QPaintEngineState& state)
	{
		if (!d_enable)
			return;
		QPaintEngine::DirtyFlags flags = state.state();
		if (flags == 0)
			return;

		if (flags & QPaintEngine::DirtyBrush)
			d_device->emplaceBack(CommandBatch::DirtyBrush, (state.brush()));
		if (flags & QPaintEngine::DirtyBrushOrigin)
			d_device->emplaceBack(CommandBatch::DirtyBrushOrigin, (state.brushOrigin()));
		if (flags & QPaintEngine::DirtyBackground)
			d_device->emplaceBack(CommandBatch::DirtyBackground, state.backgroundBrush());
		if (flags & QPaintEngine::DirtyBackgroundMode)
			d_device->emplaceBack(CommandBatch::DirtyBackgroundMode, (qint64)(state.backgroundMode()));
		if (flags & QPaintEngine::DirtyClipPath)
			d_device->emplaceBack(CommandBatch::DirtyClipPath, ClipPath{ state.clipPath(), state.clipOperation() });
		if (flags & QPaintEngine::DirtyClipRegion)
			d_device->emplaceBack(CommandBatch::DirtyClipRegion, ClipRegion{ state.clipRegion(), state.clipOperation() });
		if (flags & QPaintEngine::DirtyCompositionMode)
			d_device->emplaceBack(CommandBatch::DirtyCompositionMode, (qint64)(state.compositionMode()));
		if (flags & QPaintEngine::DirtyFont)
			d_device->emplaceBack(CommandBatch::DirtyFont, (state.font()));
		if (flags & QPaintEngine::DirtyTransform) {
			d_device->emplaceBack(CommandBatch::DirtyTransform, (state.transform()));
			d_last_tr = state.transform();
		}
		if (flags & QPaintEngine::DirtyClipEnabled)
			d_device->emplaceBack(CommandBatch::DirtyClipEnabled, (qint64)(state.isClipEnabled()));
		if (flags & QPaintEngine::DirtyPen)
			d_device->emplaceBack(CommandBatch::DirtyPen, (state.pen()));
		if (flags & QPaintEngine::DirtyHints)
			d_device->emplaceBack(CommandBatch::DirtyHints, (qint64)(state.renderHints()));
		if (flags & QPaintEngine::DirtyOpacity)
			d_device->emplaceBack(CommandBatch::DirtyOpacity, (double)(state.opacity()));
	}
	virtual QPaintEngine::Type type() const { return d_type; }
};

static int defaultDpiX()
{
	if (QCoreApplication::instance()->testAttribute(Qt::AA_Use96Dpi))
		return 96;
	if (const QScreen* screen = QGuiApplication::primaryScreen())
		return qRound(screen->logicalDotsPerInchX());
	// PI has not been initialised, or it is being initialised. Give a default dpi
	return 100;
}
static int defaultDpiY()
{
	if (QCoreApplication::instance()->testAttribute(Qt::AA_Use96Dpi))
		return 96;
	if (const QScreen* screen = QGuiApplication::primaryScreen())
		return qRound(screen->logicalDotsPerInchY());
	// PI has not been initialised, or it is being initialised. Give a default dpi
	return 100;
}

class QPaintRecord::PrivateData
{
public:
	static int& cc()
	{
		static int c = 0;
		return c;
	}
	PrivateData()
	  : engine(this)
	{
	}
	~PrivateData() noexcept {}
	CommandQueue commands;
	QPaintEngine::Type type{ QPaintEngine::Windows };
	PicturePaintEngine<PrivateData> engine;

	// Initialized on the recording thread, before publishing the record.
	const int recordingDpiX = defaultDpiX();
	const int recordingDpiY = defaultDpiY();

	ALWAYS_INLINE int count() noexcept { return commands.lastCount(); }
	template<class T>
	ALWAYS_INLINE void emplaceBack(CommandBatch::Type cmd_type, T&& value)
	{
		commands.emplaceBack(cmd_type, std::forward<T>(value));
	}
	ALWAYS_INLINE auto back() noexcept { return commands.back(); }
	ALWAYS_INLINE auto backType() noexcept { return commands.backType(); }
};

QPaintRecord::QPaintRecord(QPaintEngine::Type type, Optimizations opts)
  : d_ptr(new PrivateData())
{
	d_ptr->type = type;
	d_ptr->engine.d_type = type;
	d_ptr->engine.d_optimizations = opts;
}

void QPaintRecord::setOptimizations(QPaintRecord::Optimizations opt) noexcept
{
	d_ptr->engine.d_optimizations = opt;
}
void QPaintRecord::setOptimization(QPaintRecord::Optimization opt, bool enable) noexcept
{
	d_ptr->engine.d_optimizations.setFlag(opt, enable);
}
QPaintRecord::Optimizations QPaintRecord::optimizations() const noexcept
{
	return d_ptr->engine.d_optimizations;
}
bool QPaintRecord::testOptimization(Optimization opt) const noexcept
{
	return d_ptr->engine.d_optimizations.testFlag(opt);
}

bool QPaintRecord::isEmpty() const noexcept
{
	return d_ptr->commands.empty(); // size() == 0;
}

bool QPaintRecord::play(QPainter* p, Optimizations opts) const
{
	if (!p || !p->isActive())
		return false;

	QTransform worldMatrix = p->transform();

	worldMatrix.scale(qreal(p->device()->logicalDpiX()) / d_ptr->recordingDpiX, qreal(p->device()->logicalDpiY()) / d_ptr->recordingDpiY);

	p->setTransform(worldMatrix);
	d_ptr->commands.apply(p, opts, worldMatrix);
	return true;
}

bool QPaintRecord::play(QPainter* p) const
{
	return play(p, d_ptr->engine.d_optimizations);
}

QRectF QPaintRecord::boundingRect() const
{
	return const_cast<CommandQueue&>(d_ptr->commands).boundingRect();
}
QRectF QPaintRecord::estimateBoundingRect() const
{
	return const_cast<CommandQueue&>(d_ptr->commands).estimateBoundingRect();
}

void QPaintRecord::clear()
{
	QSharedPointer<PrivateData> ptr(new PrivateData());
	ptr->type = d_ptr->type;
	ptr->engine.d_type = d_ptr->engine.d_type;
	ptr->engine.d_optimizations = d_ptr->engine.d_optimizations;
	d_ptr = std::move(ptr);
}

void QPaintRecord::setEnabled(bool enable) noexcept
{
	d_ptr->engine.d_enable = enable;
}
bool QPaintRecord::isEnabled() const noexcept
{
	return d_ptr->engine.d_enable;
}

QPaintEngine* QPaintRecord::paintEngine() const
{
	return &d_ptr->engine;
}

int QPaintRecord::metric(PaintDeviceMetric m) const
{
	int val;
	switch (m) {
		case PdmWidth:
			val = INT_MAX;
			break;
		case PdmHeight:
			val = INT_MAX;
			break;
		case PdmWidthMM:
			val = INT_MAX;
			break;
		case PdmHeightMM:
			val = INT_MAX;
			break;
		case PdmDpiX:
		case PdmPhysicalDpiX:
			val = d_ptr->recordingDpiX;
			break;
		case PdmDpiY:
		case PdmPhysicalDpiY:
			val = d_ptr->recordingDpiY;
			break;
		case PdmNumColors:
			val = 16777216;
			break;
		case PdmDepth:
			val = 24;
			break;
		case PdmDevicePixelRatio:
			val = 1;
			break;
		case PdmDevicePixelRatioScaled:
			val = 1 * QPaintDevice::devicePixelRatioFScale();
			break;
		default:
			val = 0;
			qWarning("QPaintRecord::metric: Invalid metric command");
	}
	return val;
}

// Internal OpenGL QWindow that renders its content in a dedicated thread
class OpenGLWindow : public QWindow
{
public:
	enum GLError
	{
		CreateFailed = 1,
		MakeCurrentFailed,
		FunctionsFailed,
		PainterBeginFailed,
		WindowDestroyed
	};

	struct RenderingThread : QThread
	{
		std::atomic<OpenGLWindow*> window{ nullptr };
		QThreadOpenGLWidget* parent{ nullptr };
		CommandQueue* commands{ nullptr };

		using Clock = std::chrono::steady_clock;
		std::mutex completionMutex;
		std::condition_variable completion;
		quint64 completedFrameId = 0;
		bool exited = false;
		std::atomic<QOpenGLContext*> context{ nullptr };
		std::atomic<int> glerror{ 0 };

		// Members used for offscreen rendering
		QOffscreenSurface surface;
		QImage bufferImage;

		void waitForStartup()
		{
			std::unique_lock<std::mutex> guard(completionMutex);
			completion.wait(guard, [&] { return context.load() || exited; });
		}

		void waitForFrame(quint64 frameId, Clock::time_point start, uint budget)
		{
			std::unique_lock<std::mutex> guard(completionMutex);
			auto done = [&] { return completedFrameId >= frameId || exited; };
			if (budget == UINT_MAX)
				completion.wait(guard, done);
			else
				completion.wait_until(guard, start + std::chrono::milliseconds(budget), done);
		}

		void signalExit()
		{
			std::lock_guard<std::mutex> guard(completionMutex);
			exited = true;
			completion.notify_all();
		}

		void purgeCommands(BaseCommandBatch* cmd)
		{
			// A surface interruption has released surfaceEvent before draining.
			// Wait for the separator even if the surface is still unavailable.
			while (cmd || (cmd = commands->waitPop())) {
				const bool last = cmd->isSeparator();
				destroyCommand(cmd);
				if (last)
					break;
				cmd = nullptr;
			}
		}

		virtual void run()
		{
			// Create the opengl context
			QOpenGLContext thread_context;
			const QSurfaceFormat requestedFormat = window.load()->requestedFormat();
			thread_context.setFormat(requestedFormat);
			if (!thread_context.create()) {
				qWarning("QOpenGLContext::create() returned false");
				glerror.store(CreateFailed);
				signalExit();
				return;
			}
			{
				std::lock_guard<std::mutex> guard(completionMutex);
				context.store(&thread_context);
				completion.notify_all();
			}

			bool first = true;
			QSize surface_size;

			const int requestedSamples = requestedFormat.samples();
			std::unique_ptr<QOpenGLFramebufferObject> screenFbo;
			ImageTextureCache imageCache;

			while (OpenGLWindow* v = window.load(std::memory_order_relaxed)) {

				// retrieve commands

				BaseCommandBatch* cmd = commands->waitPop(nullptr, true);
				if (!cmd)
					break;

				ClipRect clip;

				glerror.store(0);

				{

					// Store requested size/dpi
					if (cmd->command()->count) {
						auto beg = cmd->command()->begin();
						if (beg.commandType() == CommandBatch::DrawClipRect || beg.commandType() == CommandBatch::DrawViewBackground)
							clip = *static_cast<ClipRect*>(beg.value);
					}

					const bool offscreenRendering = clip.capture;

					std::unique_ptr<QOpenGLFramebufferObject> captureFbo;
					bool drewToScreenFbo = false;

					std::unique_lock<QMutex> guard(v->surfaceEvent, std::defer_lock);
					if (!offscreenRendering) {
						guard.lock();
						if (!v->surfaceAlive || v->surfaceTeardownRequested.load(std::memory_order_acquire)) {
							guard.unlock();
							purgeCommands(cmd);
							goto publish;
						}
					}

					if (offscreenRendering)
						bufferImage = QImage();

					if (clip.pixels.isEmpty()) {
						if (guard.owns_lock())
							guard.unlock();
						purgeCommands(cmd);
						goto publish;
					}

					QSurface* target = offscreenRendering ? static_cast<QSurface*>(&surface) : static_cast<QSurface*>(v);
					if (!thread_context.makeCurrent(target)) {
						qWarning("Cannot make the rendering context current");
						glerror.store(MakeCurrentFailed);
						if (guard.owns_lock())
							guard.unlock();
						purgeCommands(cmd);
						goto publish;
					}

					QOpenGLFramebufferObjectFormat format;
					format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
					if (offscreenRendering) {
						if (requestedSamples > 1 && QOpenGLFramebufferObject::hasOpenGLFramebufferBlit())
							format.setSamples(requestedSamples);
						captureFbo.reset(new QOpenGLFramebufferObject(clip.pixels, format));
						if (!captureFbo->isValid() && format.samples() > 0) {
							format.setSamples(0);
							captureFbo.reset(new QOpenGLFramebufferObject(clip.pixels, format));
						}
						if (!captureFbo->isValid() || !captureFbo->bind()) {
							qWarning("Cannot bind the capture framebuffer");
							glerror.store(MakeCurrentFailed);
							captureFbo.reset();
							thread_context.doneCurrent();
							purgeCommands(cmd);
							goto publish;
						}
					}
					else {
						QOpenGLFramebufferObject::bindDefault();
						if (requestedSamples > 1 && QOpenGLFramebufferObject::hasOpenGLFramebufferBlit()) {
							GLint windowSamples = 0;
							thread_context.functions()->glGetIntegerv(GL_SAMPLES, &windowSamples);
							if (windowSamples == 0) {
								if (!screenFbo || screenFbo->size() != clip.pixels) {
									format.setSamples(requestedSamples);
									screenFbo.reset(new QOpenGLFramebufferObject(clip.pixels, format));
								}
								drewToScreenFbo = screenFbo->isValid() && screenFbo->format().samples() > 1 && screenFbo->bind();
								if (!drewToScreenFbo)
									QOpenGLFramebufferObject::bindDefault();
							}
						}
					}

					if (first) {
						if (QOpenGLFunctions* glFuncs = QOpenGLContext::currentContext()->functions()) {

							// First rendering: draw background
							QColor back = clip.paletteWindow;
							if (back != Qt::transparent)
								glFuncs->glClearColor(back.red() * 0.00390625, back.green() * 0.00390625, back.blue() * 0.00390625, back.alpha() * 0.00390625);
							glFuncs->glClear(GL_COLOR_BUFFER_BIT);

							// Call initializeGL()
							parent->initializeGL();
						}
						else {
							qWarning("QOpenGLContext::functions() returned null");
							glerror.store(FunctionsFailed);
							captureFbo.reset();
							thread_context.doneCurrent();
							if (guard.owns_lock())
								guard.unlock();
							purgeCommands(cmd);
							goto publish;
						}
						first = false;
					}

					{
						QSize actual_size = clip.pixels;
						if (surface_size != actual_size) {
							// Call resizeGL() in case of window size change
							surface_size = actual_size;
							parent->resizeGL(actual_size.width(), actual_size.height());
						}

						// Initialize the painter
						QOpenGLPaintDevice device(actual_size);
						device.setDevicePixelRatio(clip.dpr);
						device.setDotsPerMeterX(qRound(clip.dpiX / 0.0254));
						device.setDotsPerMeterY(qRound(clip.dpiY / 0.0254));
						QPainter p;
						if (p.begin(&device)) {
							imageCache.beginFrame(actual_size);
							QScopedValueRollback<QPainter*> active(imageCache.activePainter, &p);
							QScopedValueRollback<ImageTextureCache*> cache(currentImageCache, &imageCache);

							// Apply the first command which is a background drawing,
							// then call paintGL()
							if (cmd) {
								cmd->command()->apply(&p, clip.options, QTransform(), parent, !offscreenRendering);
								destroyCommand(cmd);
							}
							for (;;) {
								cmd = commands->waitPop(offscreenRendering ? nullptr : &v->surfaceTeardownRequested);
								if (!cmd) {
									glerror.store(WindowDestroyed);
									p.end();
									captureFbo.reset();
									screenFbo.reset();
									thread_context.doneCurrent();
									if (guard.owns_lock())
										guard.unlock();
									purgeCommands(nullptr);
									goto publish;
								}
								if (cmd->isSeparator()) {
									destroyCommand(cmd);
									break;
								}
								cmd->command()->apply(&p, clip.options);
								destroyCommand(cmd);
							}

							p.end();
						}
						else {
							qWarning("QPainter::begin() failed");
							glerror.store(PainterBeginFailed);
							captureFbo.reset();
							thread_context.doneCurrent();
							if (guard.owns_lock())
								guard.unlock();
							purgeCommands(cmd);
							goto publish;
						}
					}

					if (offscreenRendering) {
						bufferImage = captureFbo->toImage();
						bufferImage.setDevicePixelRatio(clip.dpr);
						captureFbo.reset();
					}
					else {
						if (drewToScreenFbo) {

							const QRect pixels(QPoint(0, 0), clip.pixels);
							screenFbo->release();
							thread_context.functions()->glDisable(GL_SCISSOR_TEST);
							QOpenGLFramebufferObject::blitFramebuffer(nullptr, pixels, screenFbo.get(), pixels, GL_COLOR_BUFFER_BIT, GL_NEAREST);
						}
						
						thread_context.swapBuffers(v);
						
					}

					thread_context.doneCurrent();
				}

			publish:
				std::lock_guard<std::mutex> completed(completionMutex);
				completedFrameId = clip.frameId;
				completion.notify_all();
			}
			if ((screenFbo || imageCache.hasResources()) && thread_context.makeCurrent(&surface)) {
				imageCache.releaseResources();
				screenFbo.reset();
				thread_context.doneCurrent();
			}
			context.store(nullptr);
			signalExit();
		}
	};

	QMutex surfaceEvent;
	bool surfaceAlive = true;
	std::atomic<bool> surfaceTeardownRequested{ false };

	RenderingThread thread;
	PicturePaintEngine<OpenGLWindow> trueEngine;
	QWaitCondition workReady;
	CommandQueue commands{ &workReady };
	QTransform tr;
	QPointF center;
	QThreadOpenGLWidget* widget{ nullptr };
	int inRendering{ 0 };

	qint64 lastRequestActive{ 0 };
	RenderingThread::Clock::time_point startPainting;
	uint maximumPaintTime{ 0 };
	quint64 currentFrameId = 0;

public:
	// members for PicturePaintEngine
	ALWAYS_INLINE int count() noexcept { return commands.lastCount(); }
	template<class T>
	void emplaceBack(CommandBatch::Type cmd_type, T&& value)
	{
		commands.emplaceBack(cmd_type, std::forward<T>(value));
	}
	ALWAYS_INLINE auto back() noexcept { return commands.back(); }
	ALWAYS_INLINE auto backType() noexcept { return commands.backType(); }

	OpenGLWindow(QThreadOpenGLWidget* top, const QSurfaceFormat& format)
	  : QWindow()
	  , trueEngine(this, QPaintEngine::OpenGL2)
	  , widget(top)
	{
		setSurfaceType(QSurface::OpenGLSurface);
		setFormat(format);
		trueEngine.d_begin_end = [this](bool begin, QPaintEngine*) {
			if (begin)
				startRendering();
			else
				stopRendering();
		};
		thread.window.store(this);
		thread.parent = top;
		thread.commands = &commands;
		thread.surface.setFormat(this->requestedFormat());
		thread.surface.create();
		thread.start();
	}
	~OpenGLWindow()
	{
		removeEventFilter(widget);
		stopWorker();
	}

	void stopWorker()
	{
		thread.window.store(nullptr);
		commands.stopConsumer();
		thread.wait();
	}

	void startRendering(bool capture = false)
	{
		// Start rendering from the GUI thread.
		// Automatically called by QPainter::begin()
		// or before paintEvent().

		// Check for multiple calls to startRendering()
		if (inRendering++ > 0)
			return;

		++currentFrameId;

		// Check again for QGraphicsView parent in case
		// the QGraphicsScene was changed using QGraphicsView::setScene()
		widget->updateParent();

		// Store the start time
		startPainting = RenderingThread::Clock::now();

		// Init
		trueEngine.d_device_rect = QRectF();
		bool hasClipRect = false;

		// Always start by sending to the rendering thread a ClipRect object

		if (!hasClipRect) {
			// We still need to draw the widget background.
			// By default, we use the widget palette to find
			// the background brush. If the widget is a QGraphicsView
			// viewport, try to use the QGraphicsView background brush
			// instead.

			// Reset device rectangle to ensure that all items are drawn
			trueEngine.d_device_rect = QRectF();

			// Find background brush
			QBrush background = widget->palette().brush(QPalette::Window);
			if (QGraphicsView* view = qobject_cast<QGraphicsView*>(widget->parentWidget())) {
				QBrush br = view->backgroundBrush();
				if (br.style() != Qt::NoBrush && br.color().alpha() == 255)
					background = view->backgroundBrush();
			}

			ClipRect clip{ QRectF(widget->rect()), background };
			clip.dpr = devicePixelRatio();
			clip.pixels = (QSizeF(size()) * clip.dpr).toSize();
			clip.dpiX = widget->logicalDpiX();
			clip.dpiY = widget->logicalDpiY();
			clip.options = widget->optimizations();
			clip.frameId = currentFrameId;
			clip.capture = capture;
			clip.paletteWindow = widget->palette().color(QPalette::Window); // For the first drawing only

			// Send the draw background command
			emplaceBack(CommandBatch::DrawViewBackground, std::move(clip));
		}
	}
	void stopRendering()
	{
		// Ensure this is the last stopRendering() call
		if (--inRendering > 0)
			return;

		Q_ASSERT(inRendering == 0);

		const quint64 targetFrameId = currentFrameId;

		commands.addSeparator();

		if (maximumPaintTime == 0)
			return;

		thread.waitForFrame(targetFrameId, startPainting, maximumPaintTime);
	}

	QPaintEngine* paintEngine() const { return const_cast<PicturePaintEngine<OpenGLWindow>*>(&trueEngine); }
};

class QThreadOpenGLWidget::PrivateData
{
public:
	PrivateData(QThreadOpenGLWidget* w)
	  : window(nullptr)
	{
	}
	~PrivateData()
	{
		if (widget)
			delete widget;
	}

	QPointer<OpenGLWindow> window;
	QPointer<QWidget> widget;

	QSurfaceFormat surfaceFormat{ QSurfaceFormat::defaultFormat() };
	QPaintRecord::Optimizations optimizations{ QPaintRecord::BatchCommands };
	uint maximumPaintTime{ 0 };

	// For QGraphicsScene only
	QPointer<QGraphicsView> view;
	QPointer<QGraphicsScene> scene;
	QTransform tr;
	QPointF center;
	QRectF prev;
	bool ignoreNext{ false };
	bool hadRubberBand{ false };
	QRectF rubberBand;
};

void QThreadOpenGLWidget::init(bool show_widget)
{
	// Initialize the QThreadOpenGLWidget

	if (d_data->window)
		return;

	d_data->window = new OpenGLWindow(this, d_data->surfaceFormat);
	d_data->widget = QWidget::createWindowContainer(d_data->window, this);

	d_data->window->thread.waitForStartup();

	d_data->widget->move(0, 0);
	d_data->widget->resize(this->size());
	d_data->widget->installEventFilter(this);
	d_data->window->installEventFilter(this);

	d_data->widget->setAcceptDrops(true);
	setAcceptDrops(true);

	// This is mandatory for non flickering (and actually visible) drawing
	setAttribute(Qt::WA_PaintOnScreen);
	setAttribute(Qt::WA_OpaquePaintEvent);

	d_data->widget->setMouseTracking(true);
	setMouseTracking(true);

	// Remove background from widget or we will
	// have issues with QWidget::render().
	d_data->widget->setAttribute(Qt::WA_NoSystemBackground);
	d_data->widget->setAttribute(Qt::WA_TranslucentBackground);
	// WA_PaintOnScreen here would hide the viewport paint region on X11.
	d_data->widget->setAttribute(Qt::WA_TransparentForMouseEvents);

	d_data->window->maximumPaintTime = d_data->maximumPaintTime;
	d_data->window->trueEngine.d_optimizations = d_data->optimizations;

	if (parent() && show_widget)
		show();

	if (QGraphicsView* view = qobject_cast<QGraphicsView*>(parent())) {
		view->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
		if (view->scene())
			view->scene()->update();
	}
	this->update();
}

QThreadOpenGLWidget::QThreadOpenGLWidget(const QSurfaceFormat& format, QPaintRecord::Optimizations opts, QWidget* parent)
  : QWidget(parent)
{
	d_data = new PrivateData(this);
	d_data->surfaceFormat = format;
	d_data->optimizations = opts;
	init();
}

QThreadOpenGLWidget::QThreadOpenGLWidget(QWidget* parent)
  : QWidget(parent)
{
	d_data = new PrivateData(this);
	init();
}

QThreadOpenGLWidget::~QThreadOpenGLWidget()
{
	shutdownRendering();
	delete d_data;
}

void QThreadOpenGLWidget::shutdownRendering()
{
	if (d_data->window)
		d_data->window->stopWorker();
}

QPaintEngine* QThreadOpenGLWidget::paintEngine() const
{
	const_cast<QThreadOpenGLWidget*>(this)->init();
	return d_data->window->paintEngine();
}

void QThreadOpenGLWidget::setOptimizations(QPaintRecord::Optimizations opt) noexcept
{
	d_data->optimizations = opt;
	if (d_data->window)
		d_data->window->trueEngine.d_optimizations = opt;
}
void QThreadOpenGLWidget::setOptimization(QPaintRecord::Optimization opt, bool enable) noexcept
{
	d_data->optimizations.setFlag(opt, enable);
	if (d_data->window)
		d_data->window->trueEngine.d_optimizations.setFlag(opt, enable);
}
QPaintRecord::Optimizations QThreadOpenGLWidget::optimizations() const noexcept
{
	return d_data->optimizations;
}
bool QThreadOpenGLWidget::testOptimization(QPaintRecord::Optimization opt) const noexcept
{
	return d_data->optimizations.testFlag(opt);
}

void QThreadOpenGLWidget::setMaximumPaintTime(uint msecs) noexcept
{
	d_data->maximumPaintTime = msecs;
	if (d_data->window)
		d_data->window->maximumPaintTime = msecs;
}
uint QThreadOpenGLWidget::maximumPaintTime() const noexcept
{
	return d_data->maximumPaintTime;
}

void QThreadOpenGLWidget::startRendering(bool capture)
{
	init();
	d_data->window->startRendering(capture);
}
void QThreadOpenGLWidget::stopRendering()
{
	init();
	d_data->window->stopRendering();
}

void QThreadOpenGLWidget::drawFunction(const std::function<void(QPainter*)>& fun)
{
	init();
	if (auto* window = d_data->window.data()) // Not necessary, but resolve compilation warning on some gcc versions
		window->emplaceBack(CommandBatch::DrawFunction, fun);
}

QSurfaceFormat QThreadOpenGLWidget::format() const
{
	return d_data->surfaceFormat;
}

QOpenGLContext* QThreadOpenGLWidget::context() const
{
	return d_data->window->thread.context.load(std::memory_order_relaxed);
}

QWindow* QThreadOpenGLWidget::openGLWindow() const
{
	return d_data->window;
}

QImage QThreadOpenGLWidget::toImage(bool draw_background) const
{
	qreal dpr = devicePixelRatioF();
	QSize pixels = (QSizeF(size()) * dpr).toSize();
	QImage img(pixels, QImage::Format_ARGB32);
	img.setDevicePixelRatio(dpr);
	img.fill(Qt::transparent);
	{
		QPainter p(&img);
		if (draw_background)
			p.fillRect(QRect(0, 0, width(), height()), this->palette().brush(QPalette::Window));

		const_cast<QThreadOpenGLWidget*>(this)->render(&p, QPoint(), QRegion(), QWidget::RenderFlags{});
	}
	return img;
}

void QThreadOpenGLWidget::updateParent()
{
	// Check for QGraphicsView parent

	auto* view = qobject_cast<QGraphicsView*>(parentWidget());
	if (view == d_data->view) {
		if (!view || view->scene() == d_data->scene)
			// nothing to do
			return;
	}

	if (d_data->scene) {
		disconnect(d_data->scene, SIGNAL(changed(const QList<QRectF>&)), this, SLOT(changed(const QList<QRectF>&)));
		disconnect(d_data->scene, SIGNAL(sceneRectChanged(const QRectF&)), this, SLOT(changed()));
	}
	if (d_data->view) {
		disconnect(d_data->view, SIGNAL(rubberBandChanged(QRect, QPointF, QPointF)), this, SLOT(rubberBandChanged(QRect, QPointF, QPointF)));
	}
	d_data->scene = nullptr;
	d_data->view = view;
	if (d_data->view) {
		view->setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
		d_data->scene = d_data->view->scene();
		if (d_data->scene) {
			connect(d_data->scene, SIGNAL(changed(const QList<QRectF>&)), this, SLOT(changed(const QList<QRectF>&)));
			connect(d_data->scene, SIGNAL(sceneRectChanged(const QRectF&)), this, SLOT(changed()));
		}
		connect(d_data->view, SIGNAL(rubberBandChanged(QRect, QPointF, QPointF)), this, SLOT(rubberBandChanged(QRect, QPointF, QPointF)));
	}
}

void QThreadOpenGLWidget::rubberBandChanged(QRect rubberBandRect, QPointF fromScenePoint, QPointF toScenePoint)
{
	if (fromScenePoint == QPointF() && toScenePoint == QPointF()) {
		d_data->rubberBand = QRectF();
		d_data->hadRubberBand = true;
	}
	else {
		d_data->rubberBand = (QRectF(fromScenePoint, toScenePoint));
	}
}

void QThreadOpenGLWidget::changed(const QList<QRectF>& rects)
{
	Q_UNUSED(rects);
	update();
}

bool QThreadOpenGLWidget::eventFilter(QObject* watched, QEvent* event)
{
	switch (event->type()) {
		// Do NOT filter drag events, they are already managed by QWindowContainer
		// case QEvent::DragEnter:
		// case QEvent::DragLeave:
		// case QEvent::DragMove:
		case QEvent::Drop:
		case QEvent::MouseButtonDblClick:
		case QEvent::MouseButtonPress:
		case QEvent::MouseButtonRelease:
		case QEvent::MouseMove:
		case QEvent::KeyPress:
		case QEvent::KeyRelease:
		case QEvent::TouchBegin:
		case QEvent::TouchEnd:
		case QEvent::TouchCancel:
		case QEvent::TouchUpdate:
		case QEvent::Wheel:
		case QEvent::HoverEnter:
		case QEvent::HoverLeave:
		case QEvent::HoverMove:
		case QEvent::Enter:
		case QEvent::Leave:
			if (watched == d_data->window)
				// Forward event to the QThreadOpenGLWidget
				qApp->sendEvent(this, event);
			break;
		case QEvent::Move:
			// Scroll events will move the position of the widget container,
			// but we want it to be fixed at (0,0) !
			if (watched == d_data->widget) {
				QPoint pt = d_data->widget->pos();
				if (pt != QPoint(0, 0))
					d_data->widget->move(0, 0);
				return true;
			}
			break;

		case QEvent::Expose: {
			if (watched == d_data->window && !d_data->window->isExposed() && d_data->widget->isHidden()) {
				// The widget container should never be hidden.
				// This might happen when  creating a QOpenGLWidget
				// which has a side effect of destroying other QWindow
				// instance (?). In this case, no choice but to recreate
				// the window.
				d_data->widget->removeEventFilter(this);
				d_data->window->removeEventFilter(this);
				d_data->widget->deleteLater();
				QMetaObject::invokeMethod(this, "init", Qt::QueuedConnection, Q_ARG(bool, true));
			}
			break;
		}
		case QEvent::PlatformSurface: {
			if (watched == d_data->window) {
				QPlatformSurfaceEvent* evt = static_cast<QPlatformSurfaceEvent*>(event);
				if (evt->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated) {
					std::scoped_lock<QMutex> guard(d_data->window->surfaceEvent);
					d_data->window->surfaceAlive = true;
					d_data->window->surfaceTeardownRequested.store(false, std::memory_order_release);
				}
				else if (evt->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
					// Signal before locking so a renderer waiting for GUI-produced
					// commands can end its painter and release the surface.
					d_data->window->commands.interruptSurface(d_data->window->surfaceTeardownRequested);
					std::scoped_lock<QMutex> guard(d_data->window->surfaceEvent);
					d_data->window->surfaceAlive = false;
				}
			}
		} break;
		default:
			break;
	}
	return false;
}

bool QThreadOpenGLWidget::event(QEvent* e)
{
	QEvent::Type type = e->type();
	switch (type) {
		case QEvent::ParentChange:
			// Do special stuff when the parent is a QGraphicsView
			updateParent();
			break;
		case QEvent::Show: {
			// Initialize the widget on first show
			// in case of destruction during QOpenGLWidget creation (????)
			init();
			// For unkown reason, setting the layout in init(),
			// called in the constructor, prevent the widget from
			// being displayed properly. Setting the layout at first
			// show works...
			QLayout* lay = layout();
			if (!lay) {
				lay = new QHBoxLayout();
				lay->addWidget(d_data->widget);
				lay->setContentsMargins(0, 0, 0, 0);
				setLayout(lay);
			}
		} break;
		case QEvent::Paint: {
			// Paint event (when the parent is not a QGraphicsView):
			// ensure that startRendering() and stopRendering() are
			// properly called.

			auto shared = sharedPainter();
			this->startRendering(shared != nullptr);
			uint max_time = this->maximumPaintTime();

			if (shared) {
				// Shared painter in case of QWidget::render()
				this->setMaximumPaintTime(UINT_MAX);
			}
			this->paintEvent(static_cast<QPaintEvent*>(e));
			this->stopRendering();
			if (shared) {
				// Shared painter: draw the FBO content
				this->setMaximumPaintTime(max_time);
				QPainter p(this);
				p.drawImage(QPoint(0, 0), d_data->window->thread.bufferImage);
			}
			return true;
		}
		case QEvent::Resize:
			d_data->widget->move(0, 0);
			d_data->widget->resize(this->size());
			break;
		default:
			break;
	}
	return QWidget::event(e);
}

class QOpenGLItem::PrivateData
{

public:
	struct PainterState
	{
		QPainter::RenderHints hints{};
		QPainter::CompositionMode compositionMode{};
		QStyle::State state{};
		PainterState() {}
		DEFAULT_MOVE(PainterState);
		bool operator==(const PainterState& o) const noexcept { return hints == o.hints && compositionMode == o.compositionMode && state == o.state; }
		bool operator!=(const PainterState& o) const noexcept { return !(*this == o); }
		PainterState(const QPainter* p, const QStyleOptionGraphicsItem* options)
		  : hints(p->renderHints())
		  , compositionMode(p->compositionMode())
		  , state(options->state)
		{
		}
		void toPainter(QPainter* p) const
		{
			p->setRenderHints(hints);
			p->setCompositionMode(compositionMode);
		}
	};

	QGraphicsItem* item{ nullptr };
	std::atomic<bool> dirty{ true };
	bool inDrawThroughCache{ false };
	PainterState state;
	QPaintRecord picture;

	PrivateData()
	  : picture(QPaintEngine::OpenGL2)
	{
	}
};

QOpenGLItem::QOpenGLItem(QGraphicsItem* this_item)
{
	d_data = new PrivateData();
	d_data->item = this_item;
}
QOpenGLItem::~QOpenGLItem()
{
	delete d_data;
}

void QOpenGLItem::markItemDirty(bool dirty) noexcept
{
	d_data->dirty.store(dirty);
}

struct BoolLocker
{
	bool& _val;
	BoolLocker(bool& val)
	  : _val(val)
	{
		val = true;
	}
	~BoolLocker() { _val = false; }
};

static void resetColors(QPainter* p)
{
	// p->setEnabled(false);
	const QColor no_color = QColor(121, 155, 7, 1);
	p->setPen(QPen(no_color));
	p->setBrush(QBrush(no_color));
	// p->setEnabled(true);
}

bool QOpenGLItem::drawThroughCache(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget) const
{
	// Avoid recursive calls
	if (d_data->inDrawThroughCache)
		return false;

	if (!painter->paintEngine() || painter->device() != painter->paintEngine()->paintDevice()) {
		// We are drawing using a shared painter, don't go through the rendering thread
		return false;
	}

	if ((int)painter->paintEngine()->type() == (int)QPaintRecord::CustomEngineType) {

		// Tells that we are inside drawThroughCache()
		BoolLocker lock(d_data->inDrawThroughCache);

		// painter->save();
		QPaintRecord* rec = static_cast<QPaintRecord*>(painter->device());
		PrivateData::PainterState state(painter, option);
		const bool same_state = state == d_data->state;
		if (!same_state || d_data->dirty.load(std::memory_order_relaxed)) {
			// Regenerate picture if dirty flag is set
			// or if we changed the painter state (selection, hovering...)
			d_data->picture.clear();
			d_data->picture.setOptimizations(rec->optimizations());
			{
				QPainter p(&d_data->picture);
				state.toPainter(&p);

				// Set (almost) impossible values to make sure that
				// state changes (like setting the pen) are always
				// recorded.
				d_data->picture.setEnabled(false);
				resetColors(&p);
				d_data->picture.setEnabled(true);
				d_data->item->paint(&p, option, widget);
			}
			d_data->dirty.store(false);
			d_data->state = state;
		}

		// Send the picture to the rendering pipeline
		if (!rec->d_ptr->engine.discard(d_data->picture)) {
			rec->d_ptr->emplaceBack(CommandBatch::DrawRecord, d_data->picture);
		}

		// Restore painter state
		// painter->restore();
		return true;
	}

	// Get the QThreadOpenGLWidget widget
	QThreadOpenGLWidget* ogl = qobject_cast<QThreadOpenGLWidget*>(widget);
	if (!ogl)
		// Disable caching for non QThreadOpenGLWidget viewport.
		// This could still work, but won't provide any benefits.
		return false;

	ogl->init();

	// We need to save the painter state.
	// However, the QGraphicsView might do it for us,
	// so check it first.

	bool save_painter_state = true;
	if (QGraphicsView* view = qobject_cast<QGraphicsView*>(ogl->parent()))
		if (!(view->optimizationFlags() & QGraphicsView::DontSavePainterState))
			save_painter_state = false;

	if (save_painter_state)
		painter->save();

	// Tells that we are inside drawThroughCache()
	BoolLocker lock(d_data->inDrawThroughCache);

	// Retrieve painter state
	PrivateData::PainterState state(painter, option);
	const bool same_state = state == d_data->state;
	if (!same_state || d_data->dirty.load(std::memory_order_relaxed)) {
		// Regenerate picture if dirty flag is set
		// or if we changed the painter state (selection, hovering...)
		d_data->picture.clear();
		d_data->picture.setOptimizations(ogl->optimizations());
		{
			QPainter p(&d_data->picture);
			state.toPainter(&p);

			// Set (almost) impossible values to make sure that
			// state changes (like setting the pen) are always
			// recorded.
			d_data->picture.setEnabled(false);
			resetColors(&p);
			d_data->picture.setEnabled(true);

			d_data->item->paint(&p, option, widget);
		}
		d_data->dirty.store(false);
		d_data->state = state;
	}

	// Send the picture to the rendering pipeline
	if (auto* window = ogl->d_data->window.data()) {
		if (!window->trueEngine.discard(d_data->picture))
			window->emplaceBack(CommandBatch::DrawRecord, d_data->picture);
	}

	// Restore painter state
	if (save_painter_state)
		painter->restore();

	return true;
}
