/**
 * BSD 3-Clause License
 *
 * Copyright (c) 2025, Institute for Magnetic Fusion Research - CEA/IRFM/GP3 Victor Moncada, Leo Dubus, Erwan Grelier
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

#include "VipColorMap.h"
#include "VipHistogram.h"
#include "VipNDArray.h"
#include "VipScaleMap.h"
#include "VipHash.h"
#include "VipLock.h"
#include <QDateTime>
#include <QPainter>
#include <QSet>
#include <qnumeric.h>
#include <vector>
#include <mutex>

void VipColorMap::applyColorMap(const VipInterval& interval, const VipNDArray& ar, QRgb* out) const
{
	VipNDArrayTypeView<VipRGB> view((VipRGB*)out, ar.shape());
	view = vipFunction([&](auto v) -> std::enable_if_t<std::is_arithmetic_v<decltype(v)>, QRgb> { return this->rgb(interval, v); }, ar);
}

class VipLinearColorMap::ColorStops
{
public:
	ColorStops() {}

	void insert(double pos, const QColor& color);
	QRgb rgb(VipLinearColorMap::Mode, double pos) const;
	QRgb rgbNoBoundaryCheck(VipLinearColorMap::Mode, double pos) const;
	QRgb rgbNoBoundaryCheckNoFixed(double pos, int index) const;

	QVector<double> stops() const;

	// private:

	class ColorStop
	{
	public:
		ColorStop()
		  : pos(0.0)
		  , rgb(0) {};
		ColorStop(double p, const QColor& c)
		  : pos(p)
		  , rgb(c.rgb())
		{
			r = qRed(rgb);
			g = qGreen(rgb);
			b = qBlue(rgb);
		}

		double pos;
		QRgb rgb;
		int r{ 0 }, g{ 0 }, b{ 0 };

		// step to next ColorStop. Initialised here, because insert() computes them
		// only up to the last but one stop and the colour of the last position reads
		// them: the product was zero whenever the last stop sat exactly at 1, which
		// hid it, but the read itself always happened.
		int r_step{ 0 };
		int g_step{ 0 };
		int b_step{ 0 };
		double one_on_pos_step{ 0.0 };
	};

	inline int findUpper(double pos) const;
	QVector<ColorStop> _stops;

	static int findUpper(double pos, const ColorStop* stops, int size);
	static QRgb rgbNoBoundaryCheck(VipLinearColorMap::Mode, double pos, const ColorStop* stops, int size);
	static QRgb rgbNoBoundaryCheckNoFixed(double pos, int index, const ColorStop* stops, int size);
};

void VipLinearColorMap::ColorStops::insert(double pos, const QColor& color)
{
	// Lookups need to be very fast, insertions are not so important.
	// Anyway, a balanced tree is what we need here. TODO ...

	if (pos < 0.0 || pos > 1.0)
		return;

	int index;
	if (_stops.size() == 0) {
		index = 0;
		_stops.resize(1);
	}
	else {
		index = findUpper(pos);
		if (index == _stops.size() || qAbs(_stops[index].pos - pos) >= 0.001) {
			_stops.resize(_stops.size() + 1);
			for (int i = _stops.size() - 1; i > index; i--)
				_stops[i] = _stops[i - 1];
		}
	}

	_stops[index] = ColorStop(pos, color);

	for (int i = 0; i < _stops.size() - 1; ++i) {
		_stops[i].r_step = _stops[i + 1].r - _stops[i].r;
		_stops[i].g_step = _stops[i + 1].g - _stops[i].g;
		_stops[i].b_step = _stops[i + 1].b - _stops[i].b;
		_stops[i].one_on_pos_step = 1.0 / (_stops[i + 1].pos - _stops[i].pos);
	}
}

inline QVector<double> VipLinearColorMap::ColorStops::stops() const
{
	QVector<double> positions(_stops.size());
	for (int i = 0; i < _stops.size(); i++)
		positions[i] = _stops[i].pos;
	return positions;
}

int VipLinearColorMap::ColorStops::findUpper(double pos, const VipLinearColorMap::ColorStops::ColorStop* stops, int size)
{
	int index = 0;
	int n = size;

	while (n > 0) {
		const int half = n >> 1;
		const int middle = index + half;

		if (stops[middle].pos <= pos) {
			index = middle + 1;
			n -= half + 1;
		}
		else
			n = half;
	}

	return index;
}
QRgb VipLinearColorMap::ColorStops::rgbNoBoundaryCheck(VipLinearColorMap::Mode mode, double pos, const VipLinearColorMap::ColorStops::ColorStop* stops, int size)
{
	const int index = findUpper(pos, stops, size);
	if (mode == FixedColors) {
		return stops[index - 1].rgb;
	}
	else {
		return rgbNoBoundaryCheckNoFixed(pos, index, stops, size);
	}
}
QRgb VipLinearColorMap::ColorStops::rgbNoBoundaryCheckNoFixed(double pos, int index, const VipLinearColorMap::ColorStops::ColorStop* stops, int)
{
	const ColorStop& s1 = stops[index - 1];
	// const ColorStop &s2 = _stops[index];

	const double ratio = (pos - s1.pos) * (s1.one_on_pos_step);

	const int r = s1.r + (ratio * (s1.r_step));
	const int g = s1.g + (ratio * (s1.g_step));
	const int b = s1.b + (ratio * (s1.b_step));

	return qRgb(r, g, b);
}

inline int VipLinearColorMap::ColorStops::findUpper(double pos) const
{
	int index = 0;
	int n = _stops.size();

	const ColorStop* stops = _stops.data();
	while (n > 0) {
		const int half = n >> 1;
		const int middle = index + half;

		if (stops[middle].pos <= pos) {
			index = middle + 1;
			n -= half + 1;
		}
		else
			n = half;
	}

	return index;
}

inline QRgb VipLinearColorMap::ColorStops::rgbNoBoundaryCheck(VipLinearColorMap::Mode mode, double pos) const
{
	const int index = findUpper(pos);
	if (mode == FixedColors) {
		return _stops[index - 1].rgb;
	}
	else {
		return rgbNoBoundaryCheckNoFixed(pos, index);
	}
}

inline QRgb VipLinearColorMap::ColorStops::rgbNoBoundaryCheckNoFixed(double pos, const int index) const
{
	const ColorStop& s1 = _stops[index - 1];
	// const ColorStop &s2 = _stops[index];

	const double ratio = (pos - s1.pos) * (s1.one_on_pos_step);

	const int r = s1.r + (ratio * (s1.r_step));
	const int g = s1.g + (ratio * (s1.g_step));
	const int b = s1.b + (ratio * (s1.b_step));

	return qRgb(r, g, b);
}

inline QRgb VipLinearColorMap::ColorStops::rgb(VipLinearColorMap::Mode mode, double pos) const
{
	if (pos <= 0.0)
		return _stops[0].rgb;
	if (pos >= 1.0)
		return _stops[_stops.size() - 1].rgb;

	return rgbNoBoundaryCheck(mode, pos);
}

//! Constructor
VipColorMap::VipColorMap(Format format)
  : d_format(format)
  , d_externalValue(ColorBounds)
  , d_externalColor(0)
{
}

//! Destructor
VipColorMap::~VipColorMap() {}

/// Build and return a color map of 256 colors
///
/// The color table is needed for rendering indexed images in combination
/// with using colorIndex().
///
/// \param interval Range for the values
/// \return A color table, that can be used for a QImage
QVector<QRgb> VipColorMap::colorTable(const VipInterval& interval) const
{
	QVector<QRgb> table(256);

	if (interval.isValid()) {
		const double step = interval.width() / (table.size() - 1);
		for (int i = 0; i < table.size(); i++)
			table[i] = rgb(interval, interval.minValue() + step * i);
	}

	return table;
}

template<class T>
VIP_ALWAYS_INLINE bool isNan(T)
{
	return false;
}
VIP_ALWAYS_INLINE bool isNan(float value)
{
	return value != value;
}
VIP_ALWAYS_INLINE bool isNan(double value)
{
	return value != value;
}
template<typename T>
VIP_ALWAYS_INLINE T clamp(T val, T lo, T hi)
{
	return (val > hi) ? hi : (val < lo) ? lo : val;
}

template<class V, class... T>
VIP_ALWAYS_INLINE V firstNotNan(V val, V factor, T... rem)
{
	if (!vipIsNan(val))
		return val;
	if constexpr (sizeof...(rem) != 0)
		return firstNotNan(rem...);
	else
		return (V)vipNan();
}

template<class V, class... T>
VIP_ALWAYS_INLINE V multiplyNotNan(V val, V factor, T... rem)
{
	if constexpr (sizeof...(rem) != 0)
		return val * factor + multiplyNotNan(rem...);
	else
		return val * factor;
}

template<class... T>
VIP_ALWAYS_INLINE float getPixel(T... vals)
{
	if ((vipIsNan(vals) || ...)) {
		return firstNotNan(vals...);
	}
	else
		return multiplyNotNan(vals...);
}

constexpr int colormap_numcolors = 1024;

/// @brief Minimal static size hash map used to count unique pixel values
class StaticIntegerPixelCount
{
	int d_values[256] = { 0 };
	bool d_valid[256] = { 0 };
	int d_size = 0;

public:
	StaticIntegerPixelCount() noexcept { memset(d_valid, 0, sizeof(d_valid)); }

	VIP_ALWAYS_INLINE int size() const noexcept { return d_size; }

	VIP_ALWAYS_INLINE bool insert(int val) 
	{
		if (VIP_UNLIKELY(d_size == 255))
			return false;
		auto h = vipHashValue(val);
		size_t slot = h & 255;
		size_t step = 1;
		for (;;) {
			if (!d_valid[slot]) {
				d_valid[slot] = true;
				d_values[slot] = val;
				++d_size;
				return true;
			}
			if (d_values[slot] == val)
				return false;
			slot = (slot + step) & 255;
			++step;
		}
		VIP_UNREACHABLE();
	}
};

template<class Ar>
void extractHistogramImageInternal(const Ar& img, VipNDArrayType<float>& tmp, int strength, const VipInterval& interval, VipIntervalSampleVector& out, int* indexes, int max_index)
{
	const int numcolors = colormap_numcolors;

	float* _out = tmp.ptr();
	qsizetype w = img.shape()[1];
	qsizetype h = img.shape()[0];
	qsizetype size = w * h;

	if (strength == 1) {
		VIP_PARALLEL_FOR_NUM_THREADS(vipLoopThreadCount(size))
		for (qsizetype y = 0; y < h; ++y) {
			qsizetype start = y * w;
			for (qsizetype x = 1; x < w - 1; ++x)
				_out[start + x] =
				  getPixel((float)img(vipVector(y, x - 1)), 0.1f, (float)img(vipVector(y, x)), 0.9f); // (float)img(vipVector(y, x - 1)) * 0.1f + (float)img(vipVector(y, x)) * 0.9f;

			_out[y * w] = (float)img(vipVector(y, 0));
			_out[y * w + w - 1] = (float)img(vipVector(y, w - 1));
		}
	}
	else if (strength == 2) {
		VIP_PARALLEL_FOR_NUM_THREADS(vipLoopThreadCount(size))
		for (qsizetype y = 0; y < h; ++y) {
			qsizetype start = y * w;
			for (qsizetype x = 1; x < w - 1; ++x) {
				_out[start + x] = (float)img(vipVector(y, x - 1)) * 0.1f + (float)img(vipVector(y, x)) * 0.8f + (float)img(vipVector(y, x + 1)) * 0.1f;
			}
			_out[y * w] = (float)img(vipVector(y, 0));
			_out[y * w + w - 1] = (float)img(vipVector(y, w - 1));
		}
	}
	else if (strength == 3) {
		// copy first and last lines
		auto start_last = (h - 1) * w;
		for (qsizetype x = 0; x < w; ++x) {
			_out[x] = (float)img(vipVector(0, x));
			_out[x + start_last] = (float)img(vipVector(h - 1, x));
		}

		VIP_PARALLEL_FOR_NUM_THREADS(vipLoopThreadCount(size))
		for (qsizetype y = 1; y < h; ++y) {
			qsizetype start = y * w;
			for (qsizetype x = 1; x < w - 1; ++x)
				_out[start + x] =
				  (float)img(vipVector(y, x - 1)) * 0.1f + (float)img(vipVector(y - 1, x)) * 0.05f + (float)img(vipVector(y, x)) * 0.8f + (float)img(vipVector(y, x + 1)) * 0.05f;

			_out[y * w] = (float)img(vipVector(y, 0));
			_out[y * w + w - 1] = (float)img(vipVector(y, w - 1));
		}
	}
	else {
		// copy first and last lines
		auto start_last = (h - 1) * w;
		for (qsizetype x = 0; x < w; ++x) {
			_out[x] = (float)img(vipVector(0, x));
			_out[x + start_last] = (float)img(vipVector(h - 1, x));
		}

		VIP_PARALLEL_FOR_NUM_THREADS(vipLoopThreadCount(size))
		for (qsizetype y = 1; y < h - 1; ++y) {
			qsizetype start = y * w;
			for (qsizetype x = 1; x < w - 1; ++x) {
				_out[start + x] = (float)img(vipVector(y, x - 1)) * 0.05f + (float)img(vipVector(y - 1, x)) * 0.05f + (float)img(vipVector(y + 1, x)) * 0.05f +
						  (float)img(vipVector(y, x)) * 0.8f + (float)img(vipVector(y, x + 1)) * 0.05f;
			}
			_out[y * w] = (float)img(vipVector(y, 0));
			_out[y * w + w - 1] = (float)img(vipVector(y, w - 1));
		}
	}
	int slope = -(4 - (strength - 1));
	vipExtractHistogram(tmp, out, numcolors, Vip::SameBinHeight, interval, indexes, 2, 1, max_index, 0, slope);
}

template<class Ar>
void extractHistogram(const Ar& img, VipNDArrayType<float>& tmp, int strength, const VipInterval& interval, VipIntervalSampleVector& out, int* indexes, int max_index)
{
	const int numcolors = colormap_numcolors;

	if (img.shapeCount() != 2) {
		if (vipEval(tmp, img)) {
			int slope = -(4 - (strength - 1));
			vipExtractHistogram(tmp, out, numcolors, Vip::SameBinHeight, interval, indexes, 2, 1, max_index, 0, slope);
		}
		return;
	}

	// For image only: use a kind of pseudo gaussian filter to add some diversity to the histogram

	qsizetype w = img.shape(1);
	qsizetype h = img.shape(0);

	using value_type = typename Ar::value_type;

	if (std::is_floating_point_v<value_type> && strength != 5) {

		// Check bounds
		if (interval.maxValue() < (double)std::numeric_limits<int>::max() && interval.minValue() > (double)std::numeric_limits<int>::min()) {

			// There are no values outside of bounds, now check the diversity of values.
			// With sufficient diversity (more than 50 different values), we can cast to integer first
			// in order to reduce this diversity, and rely on pixel interpolation to create 'fake' diversity.
			// This method produces better visual image quality than a true histogram equalization.
			StaticIntegerPixelCount values;
			bool convert_to_integer = false;
			for (qsizetype y = 0; y < h; ++y) {
				for (qsizetype x = 0; x < w; ++x) {
					int v = static_cast<int>(img(vipVector(y, x)));
					if(values.insert(v) && values.size() > 50){
						convert_to_integer = true;
						goto convert;
					}
				}
			}
		convert:
			if (convert_to_integer)
				return extractHistogramImageInternal(vipCast<int>(img), tmp, strength, interval, out, indexes, max_index);
		}
	}

	return extractHistogramImageInternal(img, tmp, strength, interval, out, indexes, max_index);
}

// TEST
#include <qthread.h>
#include <qapplication.h>

class VipLinearColorMap::PrivateData
{
public:
	struct RGBCompute
	{
		const VipLinearColorMap::ColorStops colorStops;
		const VipIntervalSampleVector histogram;
		VipLinearColorMap::Mode mode;
		StandardColorMap type;
		std::vector<QRgb> renderColors;
		int renderColorsCount;

		QRgb rgbFlatHistogram(const VipLinearColorMap* map, const VipInterval& interval, double value) const
		{
			// Handle NaN values
			if (isNan(value))
				return qRgba(0, 0, 0, 0);

			// value not in interval
			if (!interval.contains(value)) {
				if (map->externalValue() == ColorFixed)
					return map->externalColor();
				else if (value <= interval.minValue())
					return colorStops._stops[0].rgb;
				else
					return colorStops._stops[colorStops._stops.size() - 1].rgb;
			}
			if (histogram.isEmpty())
				return qRgba(0, 0, 0, 0);
			else if (value >= histogram.last().interval.maxValue())
				return colorStops._stops[colorStops._stops.size() - 1].rgb;
			else if (value <= histogram.first().interval.minValue())
				return colorStops._stops[0].rgb;

			int index = vipFindUpperEqual(histogram, value);
			if (index < 0 || index >= renderColorsCount)
				return qRgba(0, 0, 0, 0);

			if (histogram.size() < renderColorsCount) {
				index = (int)(index * (renderColorsCount / (double)histogram.size()) + 2.5);
			}

			return renderColors[index];
		}
		QRgb rgb(const VipLinearColorMap* map, const VipInterval& interval, double value) const
		{
			if (map->d_data->useFlatHistogram && histogram.size() && !renderColors.empty())
				return rgbFlatHistogram(map, interval, value);

			// nan value
			if (vipIsNan(value))
				return qRgba(0, 0, 0, 0);

			const double width = interval.width();
			double ratio = 0.0;
			if (width > 0.0)
				ratio = (value - interval.minValue()) / width;

			if (!interval.contains(value)) {
				if (map->externalValue() == ColorFixed)
					return map->externalColor();
				else if (ratio <= 0.0)
					return colorStops._stops[0].rgb;
				else if (ratio >= 1.0)
					return colorStops._stops[colorStops._stops.size() - 1].rgb;
			}

			return colorStops.rgbNoBoundaryCheck(mode, ratio);
		}
	};
	QSharedPointer<RGBCompute> rgb;

	ColorStops colorStops;
	VipLinearColorMap::Mode mode;
	StandardColorMap type;
	std::vector<QRgb> renderColors;
	int renderColorsCount;
	bool useFlatHistogram;
	int flatHistogramStrength;
	VipIntervalSampleVector histogram;
	std::vector<int> indexes;
	VipNDArrayType<float> tmpArray;
	VipSharedSpinlock histLock;

	size_t arrayHash = 0;
	int lastHistStrength = -1;
	VipInterval interval;

	std::atomic<size_t> hash{ 0 };

	template<class Array>
	void computeHistogram(const VipInterval& interval, const Array& array, qsizetype size, size_t hash_value)
	{
		using value_type = typename Array::value_type;
		if constexpr (std::is_arithmetic_v<value_type>) {

			if (hash_value != this->arrayHash || this->histogram.size() == 0 || this->interval != interval || this->lastHistStrength != this->flatHistogramStrength) {
				this->arrayHash = hash_value;
				this->interval = interval;
				this->lastHistStrength = this->flatHistogramStrength;
				const int num_colors = this->renderColorsCount;
				const int max_index = num_colors + 2;

				// prepare array of indexes in the histogram
				if ((int)this->indexes.size() != size)
					this->indexes.resize(size);
				// prepare histogram
				this->histogram.clear();
				// compute array histogram

				if (this->tmpArray.shape() != array.shape())
					this->tmpArray.reset(array.shape());
				extractHistogram(array, this->tmpArray, this->flatHistogramStrength, interval, this->histogram, this->indexes.data(), max_index);
				
				printf("Take new\n");
			}
			else
				printf("Keek old\n");
		}
	}
};

/// Build a color map with two stops at 0.0 and 1.0. The color
/// at 0.0 is Qt::blue, at 1.0 it is Qt::yellow.
///
/// \param format Preferred format of the color map
VipLinearColorMap::VipLinearColorMap(VipColorMap::Format format)
  : VipColorMap(format)
{
	VIP_CREATE_PRIVATE_DATA();
	d_data->mode = ScaledColors;
	d_data->type = Unknown;
	d_data->renderColorsCount = 1024;
	d_data->useFlatHistogram = false;
	d_data->flatHistogramStrength = 1;

	setColorInterval(Qt::blue, Qt::yellow);
}

using UniqueLock = std::scoped_lock<VipSharedSpinlock>;
struct SharedLock
{
	VipSharedSpinlock* lock;
	SharedLock(const VipSharedSpinlock& l) noexcept
	  : lock(const_cast<VipSharedSpinlock*>(&l))
	{
		lock->lock_shared();
	}
	~SharedLock() noexcept { lock->unlock_shared(); }
};

/// Build a color map with two stops at 0.0 and 1.0.
///
/// \param color1 Color used for the minimum value of the value interval
/// \param color2 Color used for the maximum value of the value interval
/// \param format Preferred format for the color map
VipLinearColorMap::VipLinearColorMap(const QColor& color1, const QColor& color2, VipColorMap::Format format)
  : VipColorMap(format)
{
	VIP_CREATE_PRIVATE_DATA();
	d_data->mode = ScaledColors;
	setColorInterval(color1, color2);
}

//! Destructor
VipLinearColorMap::~VipLinearColorMap()
{
	// The lock lives inside dirtyColorMap() now, so every caller gets it.
	dirtyColorMap();
}

/// \brief Set the mode of the color map
///
/// FixedColors means the color is calculated from the next lower
/// color stop. ScaledColors means the color is calculated
/// by interpolating the colors of the adjacent stops.
///
/// \sa mode()
void VipLinearColorMap::setMode(Mode mode)
{
	UniqueLock guard(d_data->histLock);
	d_data->mode = mode;
	dirtyColorMap();
}

/// \return Mode of the color map
/// \sa setMode()
VipLinearColorMap::Mode VipLinearColorMap::mode() const
{
	SharedLock guard(d_data->histLock);
	return d_data->mode;
}

VipLinearColorMap::StandardColorMap VipLinearColorMap::type() const
{
	SharedLock guard(d_data->histLock);
	return d_data->type;
}

void VipLinearColorMap::setType(VipLinearColorMap::StandardColorMap t)
{
	UniqueLock guard(d_data->histLock);
	d_data->type = t;
	dirtyColorMap();
}

void VipLinearColorMap::setUseFlatHistogram(bool enable)
{
	UniqueLock guard(d_data->histLock);
	d_data->useFlatHistogram = enable;
	dirtyColorMap();
}
bool VipLinearColorMap::useFlatHistogram() const
{
	SharedLock guard(d_data->histLock);
	return d_data->useFlatHistogram;
}

void VipLinearColorMap::setFlatHistogramStrength(int strength)
{
	UniqueLock guard(d_data->histLock);
	d_data->flatHistogramStrength = strength;
	dirtyColorMap();
}
int VipLinearColorMap::flatHistogramStrength() const
{
	SharedLock guard(d_data->histLock);
	return d_data->flatHistogramStrength;
}

/// Set the color range
///
/// Add stops at 0.0 and 1.0.
///
/// \param color1 Color used for the minimum value of the value interval
/// \param color2 Color used for the maximum value of the value interval
///
/// \sa color1(), color2()
void VipLinearColorMap::setColorInterval(const QColor& color1, const QColor& color2)
{
	UniqueLock guard(d_data->histLock);
	d_data->colorStops = ColorStops();
	d_data->colorStops.insert(0.0, color1);
	d_data->colorStops.insert(1.0, color2);
	dirtyColorMap();
}

QGradientStops VipLinearColorMap::gradientStops() const
{
	SharedLock guard(d_data->histLock);
	QGradientStops res;
	for (int i = 0; i < d_data->colorStops._stops.size(); ++i) {
		res.append(QGradientStop(d_data->colorStops._stops[i].pos, d_data->colorStops._stops[i].rgb));
	}
	return res;
}

void VipLinearColorMap::setGradientStops(const QGradientStops& stops)
{
	UniqueLock guard(d_data->histLock);
	d_data->colorStops = ColorStops();
	for (int i = 0; i < stops.size(); ++i) {
		d_data->colorStops.insert(stops[i].first, stops[i].second);
	}
	dirtyColorMap();
}

/// Add a color stop
///
/// The value has to be in the range [0.0, 1.0].
/// F.e. a stop at position 17.0 for a range [10.0,20.0] must be
/// passed as: (17.0 - 10.0) / (20.0 - 10.0)
///
/// \param value Value between [0.0, 1.0]
/// \param color Color stop
void VipLinearColorMap::addColorStop(double value, const QColor& color)
{
	UniqueLock guard(d_data->histLock);
	if (value >= 0.0 && value <= 1.0)
		d_data->colorStops.insert(value, color);
	dirtyColorMap();
}

/// \return Positions of color stops in increasing order
QVector<double> VipLinearColorMap::colorStops() const
{
	return d_data->colorStops.stops();
}

/// \return the first color of the color range
/// \sa setColorInterval()
QColor VipLinearColorMap::color1() const
{
	SharedLock guard(d_data->histLock);
	return QColor(d_data->colorStops.rgb(d_data->mode, 0.0));
}

/// \return the second color of the color range
/// \sa setColorInterval()
QColor VipLinearColorMap::color2() const
{
	SharedLock guard(d_data->histLock);
	return QColor(d_data->colorStops.rgb(d_data->mode, 1.0));
}

void VipLinearColorMap::dirtyColorMap()
{
	d_data->hash = 0;
	d_data->renderColors.clear();
	d_data->rgb.reset();
}

void VipLinearColorMap::setColorRenderCount(int num_colors)
{
	UniqueLock guard(d_data->histLock);
	if (num_colors != d_data->renderColorsCount) {
		d_data->renderColorsCount = num_colors;
		dirtyColorMap();
	}
}

int VipLinearColorMap::colorRenderCount() const
{
	SharedLock guard(d_data->histLock);
	return d_data->renderColorsCount;
}

void VipLinearColorMap::computeRenderColors()
{
	if (d_data->renderColors.empty()) {
		d_data->renderColors.resize((size_t)(d_data->renderColorsCount + 3));

		const int num_colors = d_data->renderColorsCount;
		const int multiply = num_colors - 1;
		const int max_index = num_colors + 2;

		// Make the for loop only use (almost) POD data
		const ColorStops::ColorStop* stops = d_data->colorStops._stops.constData();
		const int color_count = d_data->colorStops._stops.size();
		const QRgb ext_color = externalColor();
		const VipLinearColorMap::ExternalValue ext_value = externalValue();

		d_data->renderColors[0] = 0; // nan value
		if (ext_value == VipLinearColorMap::ColorFixed)
			d_data->renderColors[1] = ext_color;
		else
			d_data->renderColors[1] = stops[0].rgb;
		if (ext_value == VipLinearColorMap::ColorFixed)
			d_data->renderColors[(size_t)max_index] = ext_color;
		else
			d_data->renderColors[(size_t)max_index] = stops[color_count - 1].rgb;
		for (int i = 2; i < max_index; ++i) {
			d_data->renderColors[(size_t)i] = VipLinearColorMap::ColorStops::rgbNoBoundaryCheck(d_data->mode, (i - 2) / double(multiply), stops, color_count);
		}

		// Recreate the structure used to compute rgb values
		d_data->rgb = QSharedPointer<PrivateData::RGBCompute>(
		  new PrivateData::RGBCompute{ d_data->colorStops, d_data->histogram, d_data->mode, d_data->type, d_data->renderColors, d_data->renderColorsCount });
	}
}

int VipLinearColorMap::colorCount() const
{
	SharedLock guard(d_data->histLock);
	return d_data->colorStops._stops.size();
}

QRgb VipLinearColorMap::colorAt(int index)
{
	SharedLock guard(d_data->histLock);
	return d_data->colorStops._stops[index].rgb;
}

double VipLinearColorMap::stopAt(int index)
{
	SharedLock guard(d_data->histLock);
	return d_data->colorStops._stops[index].pos;
}

size_t VipLinearColorMap::hashValue() const
{
	if (auto h = d_data->hash.load(std::memory_order_relaxed))
		return h;

	SharedLock guard(d_data->histLock);
	const auto stops = d_data->colorStops;
	auto h = vipHashValue((int)d_data->mode);
	vipHashCombine(h, vipHashValue(externalColor()));
	vipHashCombine(h, vipHashValue((int)d_data->type));
	vipHashCombine(h, vipHashValue((int)d_data->renderColorsCount));
	vipHashCombine(h, vipHashValue((int)d_data->useFlatHistogram));
	vipHashCombine(h, vipHashValue((int)d_data->flatHistogramStrength));
	vipHashCombine(h, vipHashBytes(stops._stops.data(), (size_t)stops._stops.size() * sizeof(ColorStops::ColorStop)));
	if (h == 0)
		h = 1;
	d_data->hash = h;
	return h;
}

/// Map a value of a given interval into a RGB value
///
/// \param interval Range for all values
/// \param value Value to map into a RGB value
///
/// \return RGB value for value
QRgb VipLinearColorMap::rgb(const VipInterval& interval, double value) const
{
	// Get the structure for rgb conversion
	auto rgb = d_data->rgb;
	if (!rgb) {
		auto* _this = const_cast<VipLinearColorMap*>(this);
		UniqueLock guard(_this->d_data->histLock);
		_this->computeRenderColors();
		rgb = d_data->rgb;
		if (!rgb)
			return qRgba(0, 0, 0, 0);
	}
	return rgb->rgb(this, interval, value);
}

void VipLinearColorMap::applyColorMap(const VipInterval& interval, const VipNDArray& ar, QRgb* out) const
{
	UniqueLock guard(d_data->histLock);
	auto alg = vipArrayAlgorithm(
	  [&](VipArrayView<QRgb>& imout, const auto& array) {
		  using array_type = std::decay_t<decltype(array)>;
		  using value_type = typename array_type::value_type;
		  if constexpr (std::is_arithmetic_v<value_type>) {

			  const_cast<VipLinearColorMap*>(this)->computeRenderColors();

			  const int num_colors = d_data->renderColorsCount;
			  const int multiply = num_colors - 1;
			  const int max_index = num_colors + 2;
			  const qsizetype size = ar.size();
			  // Make the for loop only use (almost) POD data
			  const double one_on_width = interval.width() > 0.0 ? 1.0 / interval.width() : 0;
			  const QRgb* palette = this->d_data->renderColors.data();
			  const double min_value = interval.minValue();
			  const double factor = one_on_width * multiply;
			  if (!d_data->useFlatHistogram) {

				  vipEval(imout,
					  vipFunction(
					    [&](auto v) {
						    unsigned index = isNan(v) ? 0 : (unsigned)clamp(((double)v - min_value) * factor + 2, 1., (double)max_index);
						    return palette[index >= num_colors + 3u ? 0 : index];
					    },
					    array));
			  }
			  else {

				  d_data->computeHistogram(interval, array, ar.size(), ar.hashValue());

				  // qint64 el1 = QDateTime::currentMSecsSinceEpoch() - start;

				  if (this->d_data->histogram.size() == 0) {
					  // null histogram set all pixels to 0 (nan color)
					  QRgb val = palette[0];
					  std::fill_n(out, size, val);
				  }
				  else if (this->d_data->histogram.size() < num_colors) {
					  // small histogram, expand to num_colors
					  double f = num_colors / (double)(this->d_data->histogram.size());

					  QRgb upper = palette[num_colors - 1];
					  if (externalValue() == ColorFixed)
						  upper = externalColor();

					  vipEval(imout,
						  vipFunction(
						    [&](auto index) {
							    if (index < max_index && index > 1)
								    index = (int)(((index - 2) * f) + 2.5);
							    else if (index >= num_colors)
								    return upper;
							    // Checked after the rescaling and on an unsigned, like the
							    // computed path above: an index of 1 or less reached the
							    // subscript untouched, negative ones included, and the rescaled
							    // one was multiplied by f and never checked again.
							    const unsigned i = (unsigned)index;
							    return /* i >= num_colors + 3u ? qRgba(0, 0, 0, 0) :*/ palette[i];
						    },
						    VipArrayView<int>(this->d_data->indexes.data(), array.shape())));
				  }
				  else {
					  // histogram of size num_colors
					  // Same guard: this index comes out of the histogram pass, not out of a
					  // clamp, and it indexes an array of num_colors + 3 entries.
					  vipEval(imout,
						  vipFunction(
						    [&](auto index) {
							    const unsigned i = (unsigned)index;
							    return palette[i >= num_colors + 3u ? 0 : i];
						    },
						    VipArrayView<int>(this->d_data->indexes.data(), array.shape())));
				  }
			  }

			  return true;
		  }
		  else
			  return false;
	  },
	  ar);

	VipArrayView<QRgb> dst(out, ar.shape());
	vipEval(dst, alg);
}

/// \brief Map a value of a given interval into a color index
///
/// \param interval Range for all values
/// \param value Value to map into a color index
///
/// \return Index, between 0 and 255
unsigned char VipLinearColorMap::colorIndex(const VipInterval& interval, double value) const
{
	SharedLock guard(d_data->histLock);
	const double width = interval.width();

	if (qIsNaN(value) || width <= 0.0 || value <= interval.minValue())
		return 0;

	if (value >= interval.maxValue())
		return 255;

	const double ratio = (value - interval.minValue()) / width;

	unsigned char index;
	if (d_data->mode == FixedColors)
		index = static_cast<unsigned char>(ratio * 255); // always floor
	else
		index = static_cast<unsigned char>(qRound(ratio * 255));

	return index;
}

VipLinearColorMap* VipLinearColorMap::createColorMap(const QGradientStops& stops)
{
	VipLinearColorMap* map = new VipLinearColorMap();
	map->setColorInterval(stops.front().second, stops.back().second);
	for (int i = 1; i < stops.size() - 1; ++i) {
		map->addColorStop(stops[i].first, stops[i].second);
	}

	return map;
}

const char* VipLinearColorMap::colorMapToName(StandardColorMap map)
{
	switch (map) {
		case Autumn:
			return "autumn";
		case Bone:
			return "bone";
		case BuRd:
			return "burd";
		case Cool:
			return "cool";
		case Copper:
			return "copper";
		case Gray:
			return "gray";
		case Hot:
			return "hot";
		case Hsv:
			return "hsv";
		case Jet:
			return "jet";
		case Fusion:
			return "fusion";
		case Pink:
			return "pink";
		case Rainbow:
			return "rainbow";
		case RevealIR:
			return "revealir";
		case Spring:
			return "spring";
		case Summer:
			return "summer";
		case Sunset:
			return "sunset";
		case Viridis:
			return "viridis";
		case Visible:
			return "visible";
		case White:
			return "white";
		case Winter:
			return "winter";
		case ColorPaletteStandard:
			return "standard";
		case ColorPaletteRandom:
			return "random";
		case ColorPalettePastel:
			return "pastel";
		case ColorPalettePastel1:
			return "pastel1";
		case ColorPalettePastel2:
			return "pastel2";
		case ColorPalettePaired:
			return "paired";
		case ColorPaletteAccent:
			return "accent";
		case ColorPaletteDark2:
			return "dark2";
		case ColorPaletteSet1:
			return "set1";
		case ColorPaletteSet2:
			return "set2";
		case ColorPaletteSet3:
			return "set3";
		case ColorPaletteTab10:
			return "tab10";
		default:
			return "";
	}
}

VipLinearColorMap::StandardColorMap VipLinearColorMap::colorMapFromName(const char* name)
{
	if (strcmp(name, "autumn") == 0)
		return Autumn;
	if (strcmp(name, "bone") == 0)
		return Bone;
	if (strcmp(name, "burd") == 0)
		return BuRd;
	if (strcmp(name, "cool") == 0)
		return Cool;
	if (strcmp(name, "copper") == 0)
		return Copper;
	if (strcmp(name, "gray") == 0)
		return Gray;
	if (strcmp(name, "hot") == 0)
		return Hot;
	if (strcmp(name, "hsv") == 0)
		return Hsv;
	if (strcmp(name, "jet") == 0)
		return Jet;
	if (strcmp(name, "fusion") == 0)
		return Fusion;
	if (strcmp(name, "pink") == 0)
		return Pink;
	if (strcmp(name, "rainbow") == 0)
		return Rainbow;
	if (strcmp(name, "revealir") == 0)
		return RevealIR;
	if (strcmp(name, "spring") == 0)
		return Spring;
	if (strcmp(name, "summer") == 0)
		return Summer;
	if (strcmp(name, "sunset") == 0)
		return Sunset;
	if (strcmp(name, "viridis") == 0)
		return Viridis;
	if (strcmp(name, "visible") == 0)
		return Visible;
	if (strcmp(name, "white") == 0)
		return White;
	if (strcmp(name, "winter") == 0)
		return Winter;
	if (strcmp(name, "standard") == 0)
		return ColorPaletteStandard;
	if (strcmp(name, "random") == 0)
		return ColorPaletteRandom;
	if (strcmp(name, "pastel") == 0)
		return ColorPalettePastel;
	if (strcmp(name, "pastel1") == 0)
		return ColorPalettePastel1;
	if (strcmp(name, "pastel2") == 0)
		return ColorPalettePastel2;
	if (strcmp(name, "paired") == 0)
		return ColorPalettePaired;
	if (strcmp(name, "accent") == 0)
		return ColorPaletteAccent;
	if (strcmp(name, "dark2") == 0)
		return ColorPaletteDark2;
	if (strcmp(name, "set1") == 0)
		return ColorPaletteSet1;
	if (strcmp(name, "set2") == 0)
		return ColorPaletteSet2;
	if (strcmp(name, "set3") == 0)
		return ColorPaletteSet3;
	if (strcmp(name, "tab10") == 0)
		return ColorPaletteTab10;
	return Unknown;
}

QGradientStops VipLinearColorMap::createGradientStops(const char* name)
{
	QByteArray ar(name);
	int index = ar.indexOf(':');
	QByteArray cname = ar;
	int light = 0;
	if (index > 0) {
		cname = ar.mid(0, index);
		light = ar.mid(index + 1).toInt();
	}
	VipLinearColorMap::StandardColorMap map = colorMapFromName(cname.data());
	if (map == Unknown)
		return QGradientStops();

	QGradientStops res = createGradientStops(map);
	if (light) {
		for (QGradientStop& stop : res)
			stop.second = stop.second.lighter(light);
	}
	return res;
}

QGradientStops VipLinearColorMap::createGradientStops(StandardColorMap color_map)
{
	QGradientStops colorStops_;

	switch (color_map) {

		case VipLinearColorMap::Autumn:
			colorStops_ << QGradientStop(0, QColor(255, 0, 0)) << QGradientStop(1, QColor(255, 255, 0));
			break;
		case VipLinearColorMap::Bone:
			colorStops_ << QGradientStop(0, QColor(0, 0, 0)) << QGradientStop(0.372549, QColor(83, 83, 115)) << QGradientStop(0.749020, QColor(167, 199, 199))
				    << QGradientStop(1, QColor(255, 255, 255));
			break;
		case VipLinearColorMap::BuRd:
			colorStops_ << QGradientStop(0, QColor(0x2166AC)) << QGradientStop(0.125, QColor(0x4393C3)) << QGradientStop(0.25, QColor(0x92C5DE)) << QGradientStop(0.375, QColor(0xD1E5F0))
				    << QGradientStop(0.5, QColor(0xF7F7F7)) << QGradientStop(0.625, QColor(0xFDDBC7)) << QGradientStop(0.750, QColor(0xF4A582))
				    << QGradientStop(0.875, QColor(0xD6604D)) << QGradientStop(1, QColor(0xB2182B));
			break;

			break;
		case VipLinearColorMap::Cool:
			colorStops_ << QGradientStop(0, QColor(0, 255, 255)) << QGradientStop(1, QColor(255, 0, 255));
			break;
		case VipLinearColorMap::Copper:
			colorStops_ << QGradientStop(0, QColor(0, 0, 0)) << QGradientStop(1, QColor(255, 199, 127));
			break;
		case VipLinearColorMap::Gray:
			colorStops_ << QGradientStop(0, QColor(0, 0, 0)) << QGradientStop(1, QColor(255, 255, 255));
			break;
		case VipLinearColorMap::Hot:
			colorStops_ << QGradientStop(0, QColor(3, 0, 0)) << QGradientStop(0.372549, QColor(255, 0, 0)) << QGradientStop(0.749020, QColor(255, 255, 0))
				    << QGradientStop(1, QColor(255, 255, 255));
			break;
		case VipLinearColorMap::Hsv:
			colorStops_ << QGradientStop(0, QColor(255, 0, 0)) << QGradientStop(0.4, QColor(0, 255, 99)) << QGradientStop(0.8, QColor(199, 0, 255)) << QGradientStop(1, QColor(255, 0, 6));
			break;

		case VipLinearColorMap::Pink:
			colorStops_ << QGradientStop(0, QColor(15, 0, 0)) << QGradientStop(0.372549, QColor(195, 128, 128)) << QGradientStop(0.749020, QColor(234, 234, 181))
				    << QGradientStop(1, QColor(255, 255, 255));
			break;

		case VipLinearColorMap::Rainbow:
			colorStops_ << QGradientStop(0, QColor(0xE8ECFB)) << QGradientStop(0.045454, QColor(0xD9CCE3)) << QGradientStop(0.0909, QColor(0xCAACCB))
				    << QGradientStop(0.136, QColor(0xBA8DB4)) << QGradientStop(0.181, QColor(0xAA6F9E)) << QGradientStop(0.227, QColor(0x994F88))
				    << QGradientStop(0.272, QColor(0x882E72)) << QGradientStop(0.318, QColor(0x1965B0)) << QGradientStop(0.363, QColor(0x437DBF))
				    << QGradientStop(0.409, QColor(0x6195CF)) << QGradientStop(0.454, QColor(0x7BAFDE)) << QGradientStop(0.5, QColor(0x4EB265))
				    << QGradientStop(0.545, QColor(0x90C987)) << QGradientStop(0.591, QColor(0xCAE0AB)) << QGradientStop(0.636, QColor(0xF7F056))
				    << QGradientStop(0.682, QColor(0xF7CB45)) << QGradientStop(0.727, QColor(0xF4A736)) << QGradientStop(0.773, QColor(0xEE8026))
				    << QGradientStop(0.819, QColor(0xE65518)) << QGradientStop(0.863, QColor(0xDC050C)) << QGradientStop(0.909, QColor(0xA5170E))
				    << QGradientStop(0.954, QColor(0x72190E)) << QGradientStop(1, QColor(0x42150A));
			break;

		case VipLinearColorMap::RevealIR:
			colorStops_ << QGradientStop(0, QColor(Qt::black)) << QGradientStop(0.142, QColor(0x0616CC)) << QGradientStop(0.286, QColor(0x721381)) << QGradientStop(0.428, QColor(0xC6118B))
				    << QGradientStop(0.571, QColor(0xCC321E)) << QGradientStop(0.714, QColor(0xCF6308)) << QGradientStop(0.857, QColor(0xCCC248))
				    << QGradientStop(1., QColor(0xFFFFFF));
			break;

		case VipLinearColorMap::Spring:
			colorStops_ << QGradientStop(0, QColor(255, 0, 255)) << QGradientStop(1, QColor(255, 255, 0));
			break;

		case VipLinearColorMap::Summer:
			colorStops_ << QGradientStop(0, QColor(0, 128, 102)) << QGradientStop(1, QColor(255, 255, 102));
			break;

		case VipLinearColorMap::Viridis:
			colorStops_ << QGradientStop(0, QColor(0x440154)) << QGradientStop(0.25, QColor(0x3B528B)) << QGradientStop(0.5, QColor(0x21918C)) << QGradientStop(0.75, QColor(0x5EC962))
				    << QGradientStop(1, QColor(0xFDE725));
			break;

		case VipLinearColorMap::Visible:
			colorStops_ << QGradientStop(0, QColor(0x7E3F9A)) << QGradientStop(0.2, QColor(0x1E409A)) << QGradientStop(0.4, QColor(0x53A34C)) << QGradientStop(0.6, QColor(0xFCDB34))
				    << QGradientStop(0.8, QColor(0xED6533)) << QGradientStop(1., QColor(0xD20502));
			break;

		case VipLinearColorMap::White:
			colorStops_ << QGradientStop(0, QColor(255, 255, 255)) << QGradientStop(1, QColor(255, 255, 255));
			break;

		case VipLinearColorMap::Winter:
			colorStops_ << QGradientStop(0, QColor(0, 0, 255)) << QGradientStop(1, QColor(0, 255, 128));
			break;

		case VipLinearColorMap::Jet:

			colorStops_ << QGradientStop(0.0, QColor(0x0080)) << QGradientStop(0.03125381516298376, QColor(0x009f)) << QGradientStop(0.06250763032596753, QColor(0x00bf))
				    << QGradientStop(0.0937614454889513, QColor(0x00df)) << QGradientStop(0.12501526065193505, QColor(0x00ff)) << QGradientStop(0.1562690758149188, QColor(0x20ff))
				    << QGradientStop(0.1875228909779026, QColor(0x40ff)) << QGradientStop(0.21877670614088635, QColor(0x60ff)) << QGradientStop(0.2500305213038701, QColor(0x80ff))
				    << QGradientStop(0.28128433646685386, QColor(0x9fff)) << QGradientStop(0.3125381516298376, QColor(0xbfff)) << QGradientStop(0.34379196679282137, QColor(0xdfff))
				    << QGradientStop(0.3750457819558052, QColor(0xffff)) << QGradientStop(0.40629959711878894, QColor(0x20ffdf)) << QGradientStop(0.4375534122817727, QColor(0x40ffbf))
				    << QGradientStop(0.46880722744475645, QColor(0x60ff9f)) << QGradientStop(0.5000610426077402, QColor(0x80ff7f)) << QGradientStop(0.531314857770724, QColor(0x9fff60))
				    << QGradientStop(0.5625686729337077, QColor(0xbfff40)) << QGradientStop(0.5938224880966915, QColor(0xdfff20)) << QGradientStop(0.6250763032596752, QColor(0xffff00))
				    << QGradientStop(0.656330118422659, QColor(0xffdf00)) << QGradientStop(0.6875839335856427, QColor(0xffbf00)) << QGradientStop(0.7188377487486265, QColor(0xff9f00))
				    << QGradientStop(0.7500915639116104, QColor(0xff7f00)) << QGradientStop(0.7813453790745941, QColor(0xff6000)) << QGradientStop(0.8125991942375779, QColor(0xff4000))
				    << QGradientStop(0.8438530094005616, QColor(0xff2000)) << QGradientStop(0.8751068245635454, QColor(0xff0000)) << QGradientStop(0.9063606397265291, QColor(0xdf0000))
				    << QGradientStop(0.9376144548895129, QColor(0xbf0000)) << QGradientStop(0.9688682700524966, QColor(0x9f0000)) << QGradientStop(1.0, QColor(0x800000));

			// olorStops_ << QGradientStop(0, QColor(0x0000C1))
			//  << QGradientStop(1 / 19., QColor(0x0000E1))
			//  << QGradientStop(2. / 19., QColor(0x0003FF))
			//  << QGradientStop(3. / 19., QColor(0x0043FF))
			//  << QGradientStop(4. / 19., QColor(0x0083FF))
			//  << QGradientStop(5. / 19., QColor(0x00C2FF))
			//  << QGradientStop(6. / 19., QColor(0x02FFFD))
			//  << QGradientStop(7. / 19., QColor(0x22FFDD))
			//  << QGradientStop(8. / 19., QColor(0x42FFBD))
			//  << QGradientStop(9. / 19., QColor(0x62FF9D))
			//  << QGradientStop(10. / 19., QColor(0x82FF7D))
			//  << QGradientStop(11. / 19., QColor(0xA2FF5D))
			//  << QGradientStop(12. / 19., QColor(0xC2FF3D))
			//  << QGradientStop(13. / 19., QColor(0xE4FF1B))
			//  << QGradientStop(14. / 19., QColor(0xFFF900))
			//  << QGradientStop(15. / 19., QColor(0xFFB900))
			//  << QGradientStop(16. / 19., QColor(0xFF7900))
			//  << QGradientStop(17. / 19., QColor(0xFF3900))
			//  << QGradientStop(18. / 19., QColor(0xFC0000))
			//  << QGradientStop(1, QColor(0xDC0000));

			break;

		case VipLinearColorMap::Fusion:
			colorStops_ << QGradientStop(0, QColor(0, 0, 0)) << QGradientStop(0.143, QColor(52, 0, 141)) << QGradientStop(0.285, QColor(145, 0, 157))
				    << QGradientStop(0.428, QColor(202, 20, 131)) << QGradientStop(0.571, QColor(235, 83, 8)) << QGradientStop(0.714, QColor(250, 145, 1))
				    << QGradientStop(0.857, QColor(255, 219, 17)) << QGradientStop(1, QColor(255, 255, 255));
			break;

		case VipLinearColorMap::Sunset:
			colorStops_ << QGradientStop(0, QColor(0x364B9A)) << QGradientStop(0.1, QColor(0x4A7BB7)) << QGradientStop(0.2, QColor(0x6EA6CD)) << QGradientStop(0.3, QColor(0x98CAE1))
				    << QGradientStop(0.4, QColor(0xC2E4EF)) << QGradientStop(0.5, QColor(0xEAECCC)) << QGradientStop(0.6, QColor(0xFEDA8B))
				    << QGradientStop(0.7, QColor(0xFDB366))
				    // 1, not 0.1: the series rises to 0.9 and this last stop fell back to
				    // 0.1, where insert() merges it into the second one. The palette lost its
				    // pale low end, and its last stop no longer sat at 1.
				    << QGradientStop(0.8, QColor(0xF67E4B)) << QGradientStop(0.9, QColor(0xDD3D2D)) << QGradientStop(1, QColor(0xA50026));
			break;

		case VipLinearColorMap::ColorPaletteStandard:
			colorStops_ << QGradientStop(0, QColor(0xED1C24)) << QGradientStop(0.091, QColor(0xF17524)) << QGradientStop(0.18, QColor(0xF79700)) << QGradientStop(0.27, QColor(0xE3008E))
				    << QGradientStop(0.36, QColor(0xFCEC00)) << QGradientStop(0.45, QColor(0xAEE000)) << QGradientStop(0.54, QColor(0x00CC1D)) << QGradientStop(0.63, QColor(0x0BB4C3))
				    << QGradientStop(0.73, QColor(0x0051D4)) << QGradientStop(0.82, QColor(0x460091)) << QGradientStop(0.91, QColor(0x8414A6)) << QGradientStop(1, QColor(0xE3008E));
			break;

			// from https://personal.sron.nl/~pault/#fig:scheme_bright
		case VipLinearColorMap::ColorPaletteRandom:
			colorStops_ << QGradientStop(0, QColor(0x0077BB)) << QGradientStop(0.091, QColor(0xCC3311)) << QGradientStop(0.18, QColor(0x009988)) << QGradientStop(0.27, QColor(0x22BBEE))
				    << QGradientStop(0.36, QColor(0xEE7733)) << QGradientStop(0.45, QColor(0xEE3377)) << QGradientStop(0.54, QColor(0xBBBBBB));
			break;

		case VipLinearColorMap::ColorPalettePastel:
			colorStops_ << QGradientStop(0, QColor(0xF4EFEC)) << QGradientStop(0.14, QColor(0xF4E0E9)) << QGradientStop(0.28, QColor(0xF4D9D0)) << QGradientStop(0.43, QColor(0xF4E3C9))
				    << QGradientStop(0.57, QColor(0xB5DCE1)) << QGradientStop(0.71, QColor(0xD7E0B1)) << QGradientStop(0.86, QColor(0xD6CDC8)) << QGradientStop(1, QColor(0xCFDAF0));
			break;

		case VipLinearColorMap::ColorPalettePastel1: {
			const int count = 9;
			double step = 1. / (count - 1), start = 0;
			colorStops_ << QGradientStop(start, QColor(0xFBB4AE));
			start += step;
			colorStops_ << QGradientStop(start, QColor(0xB3CDE3));
			start += step;
			colorStops_ << QGradientStop(start, QColor(0xCCEBC5));
			start += step;
			colorStops_ << QGradientStop(start, QColor(0xDECBE4));
			start += step;
			colorStops_ << QGradientStop(start, QColor(0xFED9A6));
			start += step;
			colorStops_ << QGradientStop(start, QColor(0xFFFFCC));
			start += step;
			colorStops_ << QGradientStop(start, QColor(0xE5D8BD));
			start += step;
			colorStops_ << QGradientStop(start, QColor(0xFDDAEC));
			start += step;
			colorStops_ << QGradientStop(start, QColor(0xF2F2F2));
		} break;
		case VipLinearColorMap::ColorPalettePastel2: {
			const int count = 8;
			double step = 1. / (count - 1);
			colorStops_ << QGradientStop(0, QColor(0xB3E2CD)) << QGradientStop(step, QColor(0xFDCDAC)) << QGradientStop(step * 2, QColor(0xCBD5E8))
				    << QGradientStop(step * 3, QColor(0xF4CAE4)) << QGradientStop(step * 4, QColor(0xE6F5C9)) << QGradientStop(step * 5, QColor(0xFFF2AE))
				    << QGradientStop(step * 6, QColor(0xF1E2CC)) << QGradientStop(step * 7, QColor(0xCCCCCC));
		} break;
		case VipLinearColorMap::ColorPalettePaired: {
			const int count = 12;
			double step = 1. / (count - 1);
			colorStops_ << QGradientStop(0, QColor(0xA6CEE3)) << QGradientStop(step, QColor(0x1F78B4)) << QGradientStop(step * 2, QColor(0xB2DF8A))
				    << QGradientStop(step * 3, QColor(0x33A02C)) << QGradientStop(step * 4, QColor(0xFB9A99)) << QGradientStop(step * 5, QColor(0xE31A1C))
				    << QGradientStop(step * 6, QColor(0xFDBF6F)) << QGradientStop(step * 7, QColor(0xFF7F00)) << QGradientStop(step * 8, QColor(0xCAB2D6))
				    << QGradientStop(step * 9, QColor(0x6A3D9A)) << QGradientStop(step * 10, QColor(0xFFFF99)) << QGradientStop(step * 11, QColor(0xB15928));
		} break;
		case VipLinearColorMap::ColorPaletteAccent: {
			const int count = 8;
			double step = 1. / (count - 1);
			colorStops_ << QGradientStop(0, QColor(0x7FC97F)) << QGradientStop(step, QColor(0xBEAED4)) << QGradientStop(step * 2, QColor(0xFDC086))
				    << QGradientStop(step * 3, QColor(0xFFFF99)) << QGradientStop(step * 4, QColor(0x386CB0)) << QGradientStop(step * 5, QColor(0xF0027F))
				    << QGradientStop(step * 6, QColor(0xFDBF6F)) << QGradientStop(step * 7, QColor(0x666666));
		} break;
		case VipLinearColorMap::ColorPaletteDark2: {
			const int count = 8;
			double step = 1. / (count - 1);
			colorStops_ << QGradientStop(0, QColor(0x1B9E77)) << QGradientStop(step, QColor(0xD95F02)) << QGradientStop(step * 2, QColor(0x7570B3))
				    << QGradientStop(step * 3, QColor(0xE7298A)) << QGradientStop(step * 4, QColor(0x66A61E)) << QGradientStop(step * 5, QColor(0xE6AB02))
				    << QGradientStop(step * 6, QColor(0xA6761D)) << QGradientStop(step * 7, QColor(0x666666));
		} break;
		case VipLinearColorMap::ColorPaletteSet1: {
			const int count = 9;
			double step = 1. / (count - 1);
			colorStops_ << QGradientStop(0, QColor(0xE41A1C)) << QGradientStop(step, QColor(0x377EB8)) << QGradientStop(step * 2, QColor(0x4DAF4A))
				    << QGradientStop(step * 3, QColor(0x984EA3)) << QGradientStop(step * 4, QColor(0xFF7F00)) << QGradientStop(step * 5, QColor(0xFFFF33))
				    << QGradientStop(step * 6, QColor(0xA65628)) << QGradientStop(step * 7, QColor(0xF781BF)) << QGradientStop(step * 8, QColor(0x999999));
		} break;
		case VipLinearColorMap::ColorPaletteSet2: {
			const int count = 8;
			double step = 1. / (count - 1);
			colorStops_ << QGradientStop(0, QColor(0x66C2A5)) << QGradientStop(step, QColor(0xFC8D62)) << QGradientStop(step * 2, QColor(0x8D9DCB))
				    << QGradientStop(step * 3, QColor(0xE78AC3)) << QGradientStop(step * 4, QColor(0xA6D854)) << QGradientStop(step * 5, QColor(0xFFD92F))
				    << QGradientStop(step * 6, QColor(0xE5C494)) << QGradientStop(step * 7, QColor(0xB3B3B3));
		} break;
		case VipLinearColorMap::ColorPaletteSet3: {
			const int count = 12;
			double step = 1. / (count - 1);
			colorStops_ << QGradientStop(0, QColor(0x8DD3C7)) << QGradientStop(step, QColor(0xFFFFB3)) << QGradientStop(step * 2, QColor(0xBEBADA))
				    << QGradientStop(step * 3, QColor(0xFB8072)) << QGradientStop(step * 4, QColor(0x80B1D3)) << QGradientStop(step * 5, QColor(0xFDB462))
				    << QGradientStop(step * 6, QColor(0xB3DE69)) << QGradientStop(step * 7, QColor(0xFCCDE5)) << QGradientStop(step * 8, QColor(0xD9D9D9))
				    << QGradientStop(step * 9, QColor(0xBC80BD)) << QGradientStop(step * 10, QColor(0xCCEBC5)) << QGradientStop(step * 11, QColor(0xFFED6F));
		} break;
		case VipLinearColorMap::ColorPaletteTab10: {
			const int count = 10;
			double step = 1. / (count - 1);
			colorStops_ << QGradientStop(0, QColor(0x1F77B4)) << QGradientStop(step, QColor(0xFF7F0E)) << QGradientStop(step * 2, QColor(0x2CA02C))
				    << QGradientStop(step * 3, QColor(0xD62728)) << QGradientStop(step * 4, QColor(0x9467BD)) << QGradientStop(step * 5, QColor(0x8C564B))
				    << QGradientStop(step * 6, QColor(0xE377C2)) << QGradientStop(step * 7, QColor(0x7F7F7F)) << QGradientStop(step * 8, QColor(0xBCBD22))
				    << QGradientStop(step * 9, QColor(0x17BECF));
		} break;
		default:
			break;
	}
	return colorStops_;
}

VipLinearColorMap* VipLinearColorMap::createColorMap(VipLinearColorMap::StandardColorMap color_map)
{
	VipLinearColorMap* map = createColorMap(createGradientStops(color_map));
	map->d_data->type = color_map;
	return map;
}

class VipAlphaColorMap::PrivateData
{
public:
	QColor color;
	QRgb rgb;
};

/// Constructor
/// \param color Color of the map
VipAlphaColorMap::VipAlphaColorMap(const QColor& color)
  : VipColorMap(VipColorMap::RGB)
{
	VIP_CREATE_PRIVATE_DATA();
	d_data->color = color;
	d_data->rgb = color.rgb() & qRgba(255, 255, 255, 0);
}

//! Destructor
VipAlphaColorMap::~VipAlphaColorMap() {}

/// Set the color
///
/// \param color Color
/// \sa color()
void VipAlphaColorMap::setColor(const QColor& color)
{
	d_data->color = color;
	d_data->rgb = color.rgb();
}

/// \return the color
/// \sa setColor()
QColor VipAlphaColorMap::color() const
{
	return d_data->color;
}

/// \brief Map a value of a given interval into a alpha value
///
/// alpha := (value - interval.minValue()) / interval.width();
///
/// \param interval Range for all values
/// \param value Value to map into a RGB value
/// \return RGB value, with an alpha value
QRgb VipAlphaColorMap::rgb(const VipInterval& interval, double value) const
{
	const double width = interval.width();
	if (!qIsNaN(value) && width >= 0.0) {
		const double ratio = (value - interval.minValue()) / width;
		int alpha = qRound(255 * ratio);
		if (alpha < 0)
			alpha = 0;
		if (alpha > 255)
			alpha = 255;

		return d_data->rgb | (alpha << 24);
	}
	return d_data->rgb;
}

/// Dummy function, needed to be implemented as it is pure virtual
/// in VipColorMap. Color indices make no sense in combination with
/// an alpha channel.
///
/// \return Always 0
unsigned char VipAlphaColorMap::colorIndex(const VipInterval&, double) const
{
	return 0;
}

VipColorPalette::VipColorPalette() {}

VipColorPalette::VipColorPalette(const QVector<QColor>& colors)
  : d_colors(colors)
{
}

VipColorPalette::VipColorPalette(const QGradientStops& colors)
  : d_colors(colors.size())
{
	for (int i = 0; i < colors.size(); ++i)
		d_colors[i] = colors[i].second;
}

VipColorPalette::VipColorPalette(VipLinearColorMap::StandardColorMap map)
{
	QGradientStops stops = VipLinearColorMap::createGradientStops(map);
	d_colors.resize(stops.size());
	for (int i = 0; i < stops.size(); ++i)
		d_colors[i] = stops[i].second;
}

VipColorPalette::VipColorPalette(const QColor& c)
  : d_colors(1)
{
	d_colors[0] = c;
}

int VipColorPalette::count() const
{
	return d_colors.size();
}

const QColor& VipColorPalette::color(int i) const
{
	return d_colors[i % count()];
}

QColor VipColorPalette::color(int i, uchar alpha) const
{
	QColor c = d_colors[i % count()];
	c.setAlpha(alpha);
	return c;
}

void VipColorPalette::setColors(const QVector<QColor>& colors)
{
	d_colors = colors;
}

VipColorPalette VipColorPalette::lighter(int ligthFactor) const
{
	QVector<QColor> colors = d_colors;
	for (int i = 0; i < colors.size(); ++i)
		colors[i] = colors[i].lighter(ligthFactor);

	return VipColorPalette(colors);
}

VipColorPalette VipColorPalette::darker(int darkFactor) const
{
	QVector<QColor> colors = d_colors;
	for (int i = 0; i < colors.size(); ++i)
		colors[i] = colors[i].darker(darkFactor);

	return VipColorPalette(colors);
}

VipColorPalette VipColorPalette::reorder(int increment, int start) const
{
	QVector<QColor> colors(count());

	QSet<int> starts;
	starts.insert(start);

	int index = start;
	for (int i = 0; i < count(); i++, index += increment) {
		if (index >= count()) {
			start++;
			index = start;

			// find new start
			int j = 0;
			for (QSet<int>::iterator it = starts.begin(); it != starts.end(); ++it, ++j) {
				if (j != *it) {
					starts.insert(j);
					index = j;
					break;
				}
			}
		}

		colors[i] = color(index);
	}

	return VipColorPalette(colors);
}

bool VipColorPalette::operator==(const VipColorPalette& other)
{
	return d_colors == other.colors();
}
bool VipColorPalette::operator!=(const VipColorPalette& other)
{
	return d_colors != other.colors();
}

#include <QDataStream>

QDataStream& operator<<(QDataStream& stream, const VipColorPalette& p)
{
	return stream << p.colors();
}

QDataStream& operator>>(QDataStream& stream, VipColorPalette& p)
{
	QVector<QColor> colors;
	stream >> colors;
	p.setColors(colors);
	return stream;
}

VipArchive& operator<<(VipArchive& arch, const VipColorMap* value)
{
	arch.content("format", (int)value->format());
	arch.content("externalValue", (int)value->externalValue());
	arch.content("externalColor", value->externalColor());
	return arch;
}

VipArchive& operator>>(VipArchive& arch, VipColorMap* value)
{
	value->setFormat((VipColorMap::Format)arch.read("format").value<int>());
	VipColorMap::ExternalValue ext_value = (VipColorMap::ExternalValue)arch.read("externalValue").value<int>();
	QRgb ext_color = arch.read("externalColor").value<int>();
	value->setExternalValue(ext_value, ext_color);
	return arch;
}

VipArchive& operator<<(VipArchive& arch, const VipLinearColorMap* value)
{
	arch.content("type", (int)value->type());
	return arch.content("gradientStops", value->gradientStops());
}

VipArchive& operator>>(VipArchive& arch, VipLinearColorMap* value)
{
	value->setType((VipLinearColorMap::StandardColorMap)arch.read("type").value<int>());
	value->setGradientStops(arch.read("gradientStops").value<QGradientStops>());
	return arch;
}

VipArchive& operator<<(VipArchive& arch, const VipAlphaColorMap* value)
{
	return arch.content("color", value->color());
}

VipArchive& operator>>(VipArchive& arch, VipAlphaColorMap* value)
{
	value->setColor(arch.read("color").value<QColor>());
	return arch;
}

static int registerStreamOperators()
{
	qRegisterMetaType<VipColorPalette>();
	qRegisterMetaTypeStreamOperators<VipColorPalette>("VipColorPalette");

	qRegisterMetaType<VipColorMap*>();
	qRegisterMetaType<VipLinearColorMap*>();
	qRegisterMetaType<VipAlphaColorMap*>();

	vipRegisterArchiveStreamOperators<VipColorMap*>();
	vipRegisterArchiveStreamOperators<VipLinearColorMap*>();
	vipRegisterArchiveStreamOperators<VipAlphaColorMap*>();

	return 0;
}

static int _registerStreamOperators = vipStaticInit("registerStreamOperators", registerStreamOperators);
