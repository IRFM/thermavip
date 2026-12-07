# VipDataType library

The *VipDataType* library defines the data structures commonly exchanged between Thermavip plugins. The choice of type depends on what one sample represents. For example, a temperature image is a two-dimensional array with one numeric value per pixel. A temperature trace is a point vector with one time and one temperature per sample. A temperature histogram is a vector of bins with one interval and one count per bin.

| Plugin data | SDK type | Header |
| --- | --- | --- |
| Numeric samples on a regular grid, including images and volumes | `VipNDArray`, `VipNDArrayType<T, N>` | `VipNDArray.h` |
| Several named arrays, such as camera channels | `VipMultiNDArray` | `VipMultiNDArray.h` |
| Curve with real or complex values | `VipPointVector`, `VipComplexPointVector` | `VipVectors.h` |
| Histogram | `VipIntervalSampleVector` | `VipHistogram.h` |
| Region of interest (ROI) or group of annotations | `VipShape`, `VipSceneModel` | `VipSceneModel.h` |

The classes `VipPointVector`, `VipIntervalSampleVector` and `VipNDArray` internally use *Copy On Write (COW)* to avoid unnecessary allocations and copies. The classes `VipShape` and `VipSceneModel` use explicit sharing. This means that modifying one object will change all copies.

All of these types can be stored into `QVariant` objects. Most of them are serializable through `QDataStream` and `QTextStream`, and convertible to `QString` or `QByteArray`.

For a plugin built with CMake, link the target with `target_link_libraries(MyPlugin PRIVATE VipDataType)`, using your plugin’s target name. Include the headers for the types and algorithms you use.

## N-D array manipulation

### Shape, element type and storage

The `VipNDArray` class represents an N-dimensional array whose elements all have the same type. Use `VipNDArray` when the element type is known only at runtime. Use `VipNDArrayType<T, N>` when your algorithm knows the C++ element type `T` and the number of dimensions `N`. You can omit `N` when the rank varies. A **shape** gives the length of each dimension. For a 2D image the shape is `(height, width)`, and pixel access uses `(row, column)`. Both indices start at zero.

The SDK uses small vectors to describe positions, shapes and strides. A position identifies one element. A shape gives the number of elements along each axis. A stride gives the number of elements to advance in memory for one step along that axis. For example, a dense image with three rows and four columns has shape `(3, 4)` and strides `(4, 1)`. The element at row 1, column 2 is six elements from the beginning of the buffer.

`VipNDArrayShape` is the runtime-sized coordinate type based on `VipHybridVector` and `qsizetype`. The helper `vipVector(...)` builds a coordinate from integer arguments. This SDK revision sets `VIP_MAX_DIMS` to four. Internally, a shared `VipNDArrayHandle` keeps the array storage and layout together. It also provides the operations needed to read or convert a value of the underlying type. Plugins using the built-in numeric, complex and color types can construct arrays directly.

```cpp
#include <VipNDArray.h>
#include <QVariant>

QVariant makeTemperatureFrame()
{
    VipNDArrayType<double, 2> frame(vipVector(3, 4));  // 3 rows, 4 columns
    frame.fill(20.0);
    frame(1, 2) = 24.5;                               // row 1, column 2
    return QVariant::fromValue(VipNDArray(frame));
}
```

Store the base type `VipNDArray` in a `QVariant` so another plugin can read it with `value<VipNDArray>()`. The array retains its element type and shape. At the receiving end, use `isEmpty()`, `shapeCount()` and `dataType()` to check the input before indexing or converting it. For the frame above, `shape(0)` is 3, `shape(1)` is 4, and `size()` is 12.

| Task | API and behavior |
| --- | --- |
| Allocate by runtime type | `VipNDArray(qMetaTypeId<float>(), vipVector(rows, cols))`. Initialize the elements before reading them. |
| Read or write one generic element | `array.value(vipVector(row, col))` returns a `QVariant`. Use `array.setValue(vipVector(row, col), value)` to write. |
| Convert numeric type | `array.convert(qMetaTypeId<double>())` returns a new array. Check `isEmpty()` if conversion can fail. |
| Change dimensions while keeping the samples | `reshape(newShape)` works on a contiguous owning array with the same element count. It returns a success flag. |
| Resample onto a new grid | `array.resize(newShape, Vip::LinearInterpolation)` returns a resampled array. |
| Select a named channel | Use `VipMultiNDArray::array(name)` to retrieve a channel or `setCurrentArray(name)` to select the active one. |

### Typed access and conversion

A plugin usually receives a generic array and performs its calculation on a typed array. Constructing a `VipNDArrayType<double, 2>` from a generic array converts its elements to `double` when necessary. A dense input of the same type can share its storage. Check the number of dimensions before constructing the typed array. The template parameter `2` describes the layout the caller expects.

The following function reads an array from a `QVariant` and returns the first pixel. The return value indicates whether the input could be used.

```cpp
#include <VipNDArray.h>
#include <QVariant>

bool firstPixel(const QVariant& input, double& result)
{
    const VipNDArray array = input.value<VipNDArray>();
    if (array.isEmpty() || array.shapeCount() != 2)
        return false;

    const VipNDArrayType<double, 2> pixels(array);
    if (pixels.isEmpty())
        return false;

    result = pixels(0, 0);
    return true;
}
```

Typed access returns a C++ value or reference. For example, `pixels(row, col)` reads a `double` directly. A dense typed array also provides `ptr()` and `size()` for functions which expect a C++ buffer. A pointer obtained from a const array gives read-only access. Keep the array alive and its storage stable while using the pointer.

### Array views and shared storage

An ordinary owning array uses **copy on write**. Copying it initially shares storage. Writing through the copy gives it independent data. A **view** gives access to the same samples as its source. Use `mid(start, shape)` to edit a rectangular region and `copy()` when you need an independent snapshot.

```cpp
#include <VipNDArray.h>

void editRegion()
{
    VipNDArray frame(qMetaTypeId<int>(), vipVector(6, 8));
    frame.fill(0);

    VipNDArray region = frame.mid(vipVector(2, 3), vipVector(2, 4));
    VipNDArray snapshot = region.copy();
    region.setValue(vipVector(0, 0), 7);
    // frame at (2, 3) is now 7. The snapshot at (0, 0) still holds 0.
}
```

Dense arrays store elements in row-major order. A cropped view can have gaps between rows. Coordinate access respects those gaps. Use `dense()` when an algorithm requires contiguous storage. To work with an existing C++ buffer, use `VipNDArray::makeView(buffer, shape)` and keep the buffer valid for the lifetime of every view. A `VipNDArrayTypeView<T, N>` provides typed access when the source has the matching element type and rank.

For example, a plugin receiving a caller-owned buffer can change a sample through a typed view. The shape below describes two rows with three samples each.

```cpp
#include <VipNDArray.h>

void editExternalSample()
{
    int samples[] = {10, 11, 12, 20, 21, 22};
    VipNDArrayTypeView<int, 2> view(samples, vipVector(2, 3));
    view(1, 0) = 25;  // samples[3] now holds 25.
}
```

When a plugin needs to retain such data after the caller releases the buffer, make a `copy()` first. Use `dense()` for an algorithm that only needs a compact layout. An already contiguous view can stay shared after a call to `dense()`.

### Reshaping and resizing

For example, an array of shape `(3, 4)` can be reshaped to `(2, 6)`. All twelve values remain in their original order. Resizing the same array to `(6, 8)` requires computing values for a new grid. In that case the interpolation rule is part of the calculation. Linear interpolation is useful for a continuous measurement. Nearest-sample resizing (`Vip::NoInterpolation`) preserves discrete values such as class labels.

## Operations between arrays

### Arithmetic operators

Arithmetic on arrays is element by element. Use matching shapes for array operands. A scalar applies to every element. The SDK builds an expression and evaluates it when you assign it to an array, so several arithmetic steps can run without allocating a full array for each intermediate result.

```cpp
#include <VipNDArray.h>
#include <VipNDArrayStatistics.h>

double meanCelsius(const VipNDArrayType<double, 2>& kelvin)
{
    // The caller supplies a nonempty frame.
    VipNDArrayType<double, 2> celsius = kelvin - 273.15;
    return vipArrayMean<double>(celsius);
}
```

For example, the expression `2.0 * a + b` describes the calculation `2.0 * a(row, col) + b(row, col)` at every position. Multiplication between two arrays also works element by element. Giving the result a concrete array type evaluates the expression. Using `auto` for the expression can leave the calculation pending. When an operation accepts runtime-typed input, check that the resulting array is nonempty before using it. An unsupported operation or conversion can cause evaluation to fail and clear the destination.

### Functions working on arrays

The following operations are frequently used in processing plugins.

| Task | Main functions | Header |
| --- | --- | --- |
| Select or constrain individual values | `vipMin(a, b)`, `vipMax(a, b)`, `vipClamp` | `VipNDArrayOperations.h` |
| Work with complex data | `complex_f` and `complex_d` are aliases for the float and double forms of `std::complex`. Extract components with `vipReal` and `vipImag`. | `VipComplex.h`, `VipNDArrayOperations.h` |
| Summarize a whole array | `vipArrayMin<double>(a)`, `vipArrayMax<double>(a)`, `vipArrayMean<double>(a)`, `vipArrayStatistics` | `VipNDArrayStatistics.h` |
| Reorder axes or flip an image | `vipTranspose(a)`, `vipReverse<Vip::ReverseAxis>(a, axis)`. Axis 0 flips the rows of a 2D image. | `VipTranspose.h` |
| Rotate or otherwise transform a 2D image | `vipTransform<Vip::SrcSize>(a, transform, background)` applies a `QTransform` and keeps the source dimensions. | `VipTransform.h` |
| Filter a neighborhood | `vipConvolve<Vip::Nearest>(a, kernel, center)` uses the nearest edge sample outside the image. | `VipConvolve.h` |
| Join two arrays | `vipStack(a, b, axis)` joins along an existing axis. The other dimensions must match. | `VipStack.h` |

The evaluator can use a flat loop for contiguous arrays and coordinate access for strided inputs. OpenMP builds can split eligible loops across several threads. A typed input also gives the compiler the element type before the expression is evaluated. Runtime-typed inputs can require additional conversions.

The functions in `VipNDArrayOperations.h` can be combined with arithmetic operators in the same expression. Common families include the following.

| Values | Functions | Use |
| --- | --- | --- |
| Real numbers | `vipAbs`, `vipFloor`, `vipCeil`, `vipRound`, `vipSqrt`, `vipLog`, `vipExp` | Apply a mathematical function to each sample. |
| Comparisons and conversions | `vipIsNan`, `vipIsInf`, `vipCast<T>` | Detect special values or convert the element type within an expression. |
| Complex numbers | `vipArg`, `vipNorm`, `vipConj`, `vipComplex`, `vipPolar` | Extract phase or squared magnitude, conjugate samples, or construct complex values. |
| Color channels | `vipRed`, `vipGreen`, `vipBlue`, `vipAlpha`, `vipGrayscale` | Extract one component from a color image. |

For a custom element-wise rule, `vipFunction` takes a callable and its input arrays. For example, given a typed double array `a`, the expression `vipFunction([](double v) { return v < 0.0 ? 0.0 : v; }, a)` replaces negative samples with zero when it is evaluated.

A reduction combines many samples into one result. For example, `vipMin(a, b)` compares corresponding elements and produces an array. The reduction `vipArrayMin<double>(a)` returns one minimum for the entire array. When several measurements are needed together, use `vipArrayStatistics<double, Vip::Min | Vip::Max | Vip::Mean>(a)` and read the `min`, `max` and `mean` fields of the result.

### Transpose, reverse and stack

For a 2D array, `vipTranspose` exchanges rows and columns. For an N-D array it reverses the order of the axes. `vipReverse<Vip::ReverseAxis>` changes the order of the samples along one axis and preserves the shape. The following example shows the difference on a small image.

```cpp
#include <VipNDArray.h>
#include <VipTranspose.h>

void rearrangeSamples()
{
    VipNDArrayType<int, 2> image = {{1, 2, 3}, {4, 5, 6}};
    VipNDArray transposed = vipTranspose(image);                  // rows {1,4}, {2,5}, {3,6}
    VipNDArray flipped = vipReverse<Vip::ReverseAxis>(image, 0);  // rows {4,5,6}, {1,2,3}
}
```

To join two images vertically, use `vipStack(top, bottom, 0)`. The widths must match and the resulting height is the sum of the two heights. Use axis 1 to join images horizontally. In that case the heights must match.

### Geometric transforms and convolution

`vipTransform` applies a Qt `QTransform` to a 2D array. The output size and interpolation method are template arguments. For example, `vipTransform<Vip::SrcSize, Vip::LinearInterpolation>(image, QTransform().rotate(45), 0.0)` rotates a numeric image using a zero background. `Vip::SrcSize` keeps the original dimensions, so part of the rotated image may fall outside the result. Use `Vip::TransformBoundingRect` when the result should cover the transformed bounds.

`vipConvolve` combines neighboring samples using a small array of weights called a kernel. The kernel center specifies which weight lies over the output position. In the example below, each output pixel is the average of its 3 × 3 neighborhood.

```cpp
#include <VipNDArray.h>
#include <VipConvolve.h>

VipNDArray smoothFrame(const VipNDArrayType<double, 2>& frame)
{
    VipNDArrayType<double, 2> kernel(vipVector(3, 3));
    kernel.fill(1.0 / 9.0);
    return vipConvolve<Vip::Nearest>(frame, kernel, vipVector(1, 1));
}
```

The border rule determines what happens when the kernel extends outside the input. `Vip::Nearest` repeats the nearest edge value. `Vip::Wrap` takes samples from the opposite edge. `Vip::Avoid` keeps the original sample at positions where the full kernel does not fit.

## Working with QImage

`vipToArray(image)` in `VipNDArray.h` converts a `QImage` to a 2D array. For color images, it converts the pixels to Qt’s ARGB32 format and stores them as `VipRGB`. The grayscale formats `Format_Grayscale8` and `Format_Grayscale16` produce numeric arrays with 8-bit and 16-bit unsigned elements, respectively.

Grayscale scanlines in a `QImage` may include alignment padding. In this revision the grayscale conversion reads the buffer as tightly packed. If `bytesPerLine()` exceeds the width times the pixel size, copy each row from `constScanLine(row)` into a typed array to preserve the measurements.

For the reverse conversion, `vipToImage(array)` in `VipNDArrayOperations.h` accepts a 2D `VipRGB` or `VipRGBf` array and returns a `QImage`. Other element types yield a null image. Keep a measurement image in its numeric type for calculations. Map measurements to colors when preparing a display image.

The following function marks the first pixel of a color image. It converts the input to ARGB32 explicitly so the pixel type is known, even if the caller supplied a grayscale image.

```cpp
#include <QImage>
#include <VipNDArray.h>

QImage markFirstPixel(const QImage& input)
{
    VipNDArray image = vipToArray(input.convertToFormat(QImage::Format_ARGB32));
    if (image.isEmpty())
        return {};

    VipNDArrayTypeView<VipRGB, 2> pixels(image);
    pixels(0, 0) = VipRGB(255, 0, 0);
    return vipToImage(image);
}
```

## Time series

A `VipPointVector` holds ordered `VipPoint(x, y)` samples. The x coordinate can represent time, distance or another independent variable. A `VipComplexPointVector` pairs each real x coordinate with a complex y value. Both use the SDK’s circular vector container and support `append()`, indexing and iteration.

```cpp
#include <VipNDArray.h>
#include <VipUtils.h>
#include <VipVectors.h>

VipPointVector makeTrace()
{
    VipPointVector trace;
    trace.append(VipPoint(0.0, 20.0));
    trace.append(VipPoint(0.5, 24.5));

    VipNDArray time = vipExtractXValues(trace);
    VipNDArray temperature = vipExtractYValues(trace);
    VipNDArray corrected = temperature + 0.25;
    return vipCreatePointVector(time, corrected);
}
```

- **Convert a curve.** Use `vipExtractXValues` and `vipExtractYValues` to obtain 1D arrays. Use `vipCreatePointVector` or `vipCreateComplexPointVector` to combine equally sized x and y arrays. Use `vipSetYValues` to replace the measurements in an existing curve.
- **Align multiple curves.** Supply curves in increasing x order to `vipResampleVectors` and check its boolean result. It updates the curves to share x coordinates. The default uses their overlapping range and interpolates y values. `vipResampleVectorsAsNDArray` returns a table with one row per shared x, the x values in column 0 and one y column per curve.
- **Exchange points with Qt.** Use the free functions `vipToPointF(trace)` and `vipToPointVector(qtPoints)` to convert between SDK samples and `QVector<QPointF>`. Use `vipBoundingRect(trace)` for the curve bounds. These three helpers are in `VipVectors.h`. The extraction and resampling helpers are in `VipUtils.h`.

### Resampling onto common timestamps

Two acquisition channels can cover the same period and still have different timestamps. Comparing samples by index would then pair measurements taken at different times. The resampling functions in `VipUtils.h` use the x coordinates to construct a common time axis.

For example, suppose channel A has timestamps 0, 1 and 2, while channel B has timestamps 0 and 2. With the default intersection and interpolation strategy, B receives a value at time 1, halfway between its two measurements. The table returned below has three columns containing time, A and B.

```cpp
#include <VipNDArray.h>
#include <VipUtils.h>

VipNDArray alignedChannels(const VipPointVector& a, const VipPointVector& b)
{
    const QList<VipPointVector> channels = {a, b};
    return vipResampleVectorsAsNDArray(channels);
}
```

Use the list overload of `vipResampleVectors` with an explicit positive `x_step` when the output needs a regular time step. Use `Vip::ResampleUnion` when the combined time range is required. The flag `Vip::ResamplePadd0` allows a padding value outside the range of an individual curve. The point types use the SDK coordinate type `vip_double`, whose precision depends on the build. Complex curves use `complex_d` for y.

## Histograms

A `VipIntervalSampleVector` holds one `VipIntervalSample` per bin. Read `bin.interval.minValue()` and `bin.interval.maxValue()` for its edges, and `bin.value` for its count. The interval describes the measured values, such as degrees Celsius.

```cpp
#include <VipHistogram.h>
#include <VipNDArray.h>

bool temperatureHistogram(const VipNDArray& temperatures,
                          VipIntervalSampleVector& bins)
{
    VipNDArray samples = temperatures.dense();
    return vipExtractHistogram(samples, bins, 32, Vip::SameBinWidth);
}
```

`vipExtractHistogram` takes a nonempty, contiguous array of arithmetic values and writes the bins to its second argument. Check its return value before using the output. Use `Vip::SameBinWidth` for equal-width intervals or `Vip::SameBinHeight` to aim for similar counts per bin. An optional fifth argument, such as `VipInterval(10.0, 40.0)`, limits the range used for the histogram.

The number of returned bins depends on the input. With the default bin count of `-1`, the function counts distinct values. For example, samples `{10, 10, 12}` give two bins with counts 2 and 1. Requesting 32 bins for these same samples still gives two bins. Iterate over the returned vector when reading the result. NaN samples are skipped.

A plugin can also construct a histogram from counts supplied by a device. In `VipIntervalSample(value, interval)` the first argument is the bin value. The following bin holds five observations in the range from 10 inclusive to 20 exclusive.

```cpp
#include <VipVectors.h>

VipIntervalSampleVector deviceHistogram()
{
    VipIntervalSampleVector bins;
    bins.append(VipIntervalSample(5, VipInterval(10, 20, VipInterval::ExcludeMaximum)));
    return bins;
}
```

## Scene models

A `VipShape` describes a point, polygon, polyline or painter path. A `VipSceneModel` groups shapes under text labels. Use them to keep a detector’s regions together, attach names or attributes, and measure the same area across successive frames.

```cpp
#include <VipSceneModel.h>

VipSceneModel makeRegions()
{
    VipSceneModel regions;
    VipShape sensor(QRectF(30, 10, 8, 4));  // x, y, width, height
    sensor.setName(QStringLiteral("Sensor A"));
    regions.add(QStringLiteral("Sensors"), sensor);
    return regions;
}
```

Shape geometry uses Qt’s `(x, y)` convention. The rectangle above starts at column 30, row 10. For a numeric frame with its origin at `(0, 0)`, use `sensor.statistics(frame, QPoint(0, 0), Vip::Mean)` and read the result’s `mean` field. Use `sensor.histogram(32, frame)` to count only the pixels inside the shape.

Shapes and scene models use **explicit sharing**. If you copy a shape and change its name or geometry, both handles see the edit. Use `shape.copy()` or `scene.copy()` when the original must remain independent.

### Extracting a time series from a region

A plugin can reuse one shape for all the frames in a video. For each frame, measure the pixels covered by the shape and append the result at the frame timestamp. The resulting `VipPointVector` can be passed to a curve display or resampled with another channel.

```cpp
#include <VipNDArray.h>
#include <VipSceneModel.h>
#include <VipVectors.h>

void appendRegionMean(VipPointVector& trace, vip_double time,
                      const VipNDArrayType<double, 2>& frame, const VipShape& region)
{
    if (frame.isEmpty() || !region.isValid())
        return;

    const auto stats = region.statistics(frame, QPoint(0, 0), Vip::Mean);
    if (stats.count > 0)
        trace.append(VipPoint(time, stats.mean));
}
```

The image offset is the position of its top-left pixel in the shape’s coordinate system. Use `QPoint(0, 0)` for a full image whose origin is zero. For a crop starting at column 30 and row 10, pass `QPoint(30, 10)` if the shape is still expressed in full-image coordinates. A polyline shape also provides `polyline(frame, offset)` for extracting a profile along the line.

Use `scene.groups()` to list the group names and `scene.shapes(group)` to retrieve their shapes. A shape can store additional metadata with `setAttribute(name, value)`. A plugin that tracks interactive edits can connect to the signals provided by `scene.shapeSignals()`.

## Exchanging and saving data

`QVariant::fromValue(trace)` and `QVariant::fromValue(bins)` store a point vector and a histogram with their SDK types. Read them back with `value<VipPointVector>()` or `value<VipIntervalSampleVector>()`. For arrays, use the base-type convention shown in the first example. This preserves a common interface between a plugin that produces data and another that consumes it.

`VipUtils.h` declares binary (`QDataStream`) and text (`QTextStream`) stream operators for real point vectors, complex point vectors and histogram samples stored in a vector. `VipNDArray` also provides `save()` and `load()` for files or Qt devices. Check the returned boolean before using loaded data or reporting a successful save.

## Source reference

Based on [VipDataType headers and implementations](../src/DataType).
