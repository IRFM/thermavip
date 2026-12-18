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

#ifndef VIP_NDARRAY_H
#define VIP_NDARRAY_H

#include <QDateTime>
#include <QMetaType>
#include <QVariant>
#include <QImage>

#include "VipArrayBase.h"
#include "VipRgb.h"
#include "VipHybridVector.h"
#include "VipIterator.h"
#include "VipLongDouble.h"

/// \addtogroup DataType
/// @{

namespace detail
{
	template<class Dst, class T>
	struct ProcessList
	{
		static constexpr qsizetype count = 0;

		static void shape(VipNDArrayShape&, const T&) noexcept { ; }

		static qsizetype process(Dst dst, qsizetype index, qsizetype size, const T& value) noexcept
		{
			if (index < size)
				dst[index] = value;
			return index + 1;
		}
	};
	template<class Dst, class T>
	struct ProcessList<Dst, std::initializer_list<T>>
	{
		static constexpr qsizetype count = ProcessList<Dst, T>::count + 1;

		static void shape(VipNDArrayShape& sh, const std::initializer_list<T>& init) noexcept
		{
			sh.push_back(init.end() - init.begin());
			ProcessList<Dst, T>::shape(sh, *init.begin());
		}

		static qsizetype process(Dst dst, qsizetype index, qsizetype size, const std::initializer_list<T>& value) noexcept
		{
			for (const T* it = value.begin(); it != value.end(); ++it) {
				index = ProcessList<Dst, T>::process(dst, index, size, *it);
			}
			return index;
		}
	};
}

// Forward declarations

template<class T, qsizetype NDims>
class VipNDArrayType;
template<class T, qsizetype NDims>
class VipNDArrayTypeView;

/// \a VipNDArray represents a N-dimension array of any data type. It uses internally implicit sharing (Copy On Write) based on the #VipNDArrayHandle structure
/// to reduce memory usage and to avoid the needless copying of data.
///
/// All relevant data (data pointer, array size, shape) are internally stored in a shared pointer of #VipNDArrayHandle. You can use #vipCreateArrayHandle
/// to create such object for a specific data type, and #vipRegisterArrayType to register a #VipSharedHandle for a specific type.
///
/// The shape of a VipNDArray is represented through a #VipNDArrayShape object. To create #VipNDArrayShape objects, you can use the helper function #vipVector.
///
/// \a VipNDArray stores the data in row major order in a linear memory storage. For a 2D array, the height is the dimension of index 0, the width is the dimension of index 1.
class VIP_DATA_TYPE_EXPORT VipNDArray : public VipNDArrayBase<VipNDArray>
{

public:
	friend VIP_DATA_TYPE_EXPORT QDataStream& operator<<(QDataStream&, const VipNDArray&);
	friend VIP_DATA_TYPE_EXPORT QDataStream& operator>>(QDataStream&, VipNDArray&);

	static const qsizetype access_type = Vip::Position | Vip::Cwise;
	typedef VipNDArray view_type;

	/// Supported file formats to save/load VipNDArray
	enum FileFormat
	{
		Text,	   //! Save/load using QTextStream (up to 2D array)
		Binary,	   //! Save/load using QDataStream
		Image,	   //! Save/load using QImage::load
		AutoDetect //! Find the format based on filename: image suffixes like '*.png' will use QImage, *.txt uses QTextStream, other suffixes uses QDataStream
	};
	/// Returns a view on given VipNDArray
	static VipNDArray makeView(const VipNDArray& other);
	/// Returns a view on given array
	static VipNDArray makeView(void* ptr, int data_type, const VipNDArrayShape& shape, const VipNDArrayShape& strides = VipNDArrayShape());
	/// Returns a view on given array
	template<class T>
	static VipNDArray makeView(const T* ptr, const VipNDArrayShape& shape, const VipNDArrayShape& strides = VipNDArrayShape())
	{
		vipRegisterStandardArrayHandle<T>();
		return makeView(const_cast<void*>((const void*)ptr), qMetaTypeId<T>(), shape, strides);
	}

	/// Construct a null VipNDArray object (isNull() == true)
	VipNDArray() noexcept;

	/// Copy constructor
	VipNDArray(const VipNDArray& other) noexcept
	  : m_handle(other.sharedHandle())
	{
	}
	/// Move constructor
	VipNDArray(VipNDArray&& other) noexcept;

	template<class Derived>
	VipNDArray(const VipNDArrayBase<Derived>& other)
	  : VipNDArray()
	{
		const Derived& d = static_cast<const Derived&>(other);
		if (!d.isEmpty()) {
			*this = VipNDArray(d.dataType(), d.shape());
			if (!isEmpty() && !d.convert(data(), dataType(), shape(), strides()))
				clear();
		}
	}

	/// Create a VipNDArray from a #VipSharedHandle
	VipNDArray(const VipSharedHandle& handle)
	  : m_handle(handle)
	{
	}
	/// Create and allocate a VipNDArray of data type \a data_type and shape \a shape
	VipNDArray(int data_type, const VipNDArrayShape& shape);
	/// Create and allocate a VipNDArray of data type \a data_type and shape \a shape.
	/// Performs a deep copy of the data pointer \a ptr into the array
	VipNDArray(const void* ptr, int data_type, const VipNDArrayShape& shape);
	/// Load array from file. The array is null if the file could not be read.
	///
	/// Explicit on purpose: with a default second argument this is a converting
	/// constructor, so every function taking a const VipNDArray& used to accept a
	/// string literal and read the file it names, with no conversion visible at the
	/// call site.
	/// \sa #VipNDArray::load
	explicit VipNDArray(const char* filename, FileFormat format = AutoDetect)
	  : VipNDArray()
	{
		if (!load(filename, format))
			clear();
	}
	/// Load array from a QIODevice. The array is null if the device could not be read.
	/// \sa #VipNDArray::load
	explicit VipNDArray(QIODevice* device, FileFormat format = AutoDetect)
	  : VipNDArray()
	{
		if (!load(device, format))
			clear();
	}
	/// Create and allocate a VipNDArray of template data type \a T and shape \a shape.
	/// Performs a deep copy of the data pointer \a ptr into the array
	template<class T>
	VipNDArray(const T* ptr, const VipNDArrayShape& shape)
	  : VipNDArray(vipCreateArrayHandle<T>(VipNDArrayShape()))
	{
		import(ptr, qMetaTypeId<T>(), shape);
	}

	/// Create a VipNDArray of template data type \a T and shape \a shape.
	/// The VipNDArray takes ownership of \a ptr and will delete it either with the custom deleter or with delete[].
	template<class T>
	VipNDArray(T* ptr, const VipNDArrayShape& shape, const VipDeleteFunction& del)
	  : VipNDArray(vipCreateArrayHandle<T>(ptr, shape, del))
	{
	}

	template<class T>
	VipNDArray(const T& expression, typename std::enable_if<VipIsExpression<T>::value, void>::type* = nullptr);

	template<class T>
	VipNDArray(std::initializer_list<T> init)
	  : VipNDArray()
	{
		using init_type = std::initializer_list<T>;
		VipNDArrayShape shape;
		detail::ProcessList<T*, init_type>::shape(shape, init);
		setSharedHandle(vipCreateArrayHandle<T>(shape));
		detail::ProcessList<T*, init_type>::process(static_cast<T*>(data()), 0, size(), init);
	}

	template<class T>
	VipNDArray(std::initializer_list<std::initializer_list<T>> init)
	  : VipNDArray()
	{
		using init_type = std::initializer_list<std::initializer_list<T>>;
		VipNDArrayShape shape;
		detail::ProcessList<T*, init_type>::shape(shape, init);
		setSharedHandle(vipCreateArrayHandle<T>(shape));
		detail::ProcessList<T*, init_type>::process(static_cast<T*>(data()), 0, size(), init);
	}

	template<class T>
	VipNDArray(std::initializer_list<std::initializer_list<std::initializer_list<T>>> init)
	  : VipNDArray()
	{
		using init_type = std::initializer_list<std::initializer_list<std::initializer_list<T>>>;
		VipNDArrayShape shape;
		detail::ProcessList<T*, init_type>::shape(shape, init);
		setSharedHandle(vipCreateArrayHandle<T>(shape));
		detail::ProcessList<T*, init_type>::process(static_cast<T*>(data()), 0, size(), init);
	}

	~VipNDArray() noexcept = default;

	/// Returns true if the inner stride is 1
	VIP_ALWAYS_INLINE bool innerUnstrided() const noexcept { return strides().last() == 1; }
	/// Returns true is the N-D array is untridded (one chunk of contiguous memory)
	bool isUnstrided() const noexcept;

	/// Returns the number of dimensions
	VIP_ALWAYS_INLINE qsizetype shapeCount() const noexcept { return handle()->shape.size(); }
	/// Returns the array full shape
	VIP_ALWAYS_INLINE const VipNDArrayShape& shape() const noexcept { return handle()->shape; }
	/// Returns the dimension at index \a i
	VIP_ALWAYS_INLINE qsizetype shape(qsizetype i) const noexcept { return handle()->shape[i]; }
	/// Returns the array strides
	VIP_ALWAYS_INLINE const VipNDArrayShape& strides() const noexcept { return handle()->strides; }
	/// Returns the stride at index \a i
	VIP_ALWAYS_INLINE qsizetype stride(qsizetype i) const noexcept { return handle()->strides[i]; }
	/// Returns the array size (multiplication of all dimensions)
	VIP_ALWAYS_INLINE qsizetype size() const noexcept { return handle()->size; }
	/// Returns the array data type size.
	/// For instance, it will return 4 for 32bits integer arrays and 8 for double arrays.
	qsizetype dataSize() const noexcept { return handle()->dataSize(); }
	/// Returns the data type identifier based on qt meta type system.
	/// For instance, it will return QMetaType::Int for 32bits integer arrays.
	int dataType() const noexcept { return handle()->dataType(); }
	/// Returns the data type name
	const char* dataName() const noexcept { return handle()->dataName(); }
	/// Returns true if the array is null (null data type)
	bool isNull() const noexcept { return (handle() == vipNullHandlePtr()) || handle()->dataType() == 0; }
	/// Returns true if the array is empy (null data type or null size)
	bool isEmpty() const noexcept { return isNull() || !handle()->size || !handle()->opaque; }

	/// Returns the underlying data pointer
	VIP_ALWAYS_INLINE void* data() { return handle()->opaque; }

	/// Returns the underlying data pointer
	VIP_ALWAYS_INLINE const void* data() const noexcept { return handle()->opaque; }

	/// Returns the underlying data pointer
	VIP_ALWAYS_INLINE const void* constData() const noexcept { return handle()->opaque; }

	/// Returns true if this array can be converted into another array of data type \a out_type
	bool canConvert(int out_type) const noexcept;
	/// Returns true if this array can be converted into another array of data type \a T
	template<class T>
	bool canConvert() const noexcept
	{
		return canConvert(qMetaTypeId<T>());
	}

	/// Fill the array with given value. Returns true on success.
	bool fill(const QVariant& value);

	/// Returns a deep copy of this array
	VipNDArray copy() const;
	/// Returns a deep copy of this array if it is not unstridded, or a new reference to this array
	VipNDArray dense() const
	{
		if (!isUnstrided() || isView())
			return copy();
		return *this;
	}

	/// Load a ND array from a file based on given file format
	bool load(const char* filename, FileFormat format = AutoDetect);
	/// Load a ND array from a QIODevice based on given file format.
	/// If \a format is \a AutoDetect, this function uses binary format.
	bool load(QIODevice* device, FileFormat format);

	/// Save array to file based on given file format
	bool save(const char* filename, FileFormat format = AutoDetect);
	/// Save array to a QIODevice based on given file format.
	/// If \a format is \a AutoDetect, this function uses binary format.
	bool save(QIODevice* device, FileFormat format);

	/// Convert this array to given data type
	VipNDArray convert(int out_type) const;

	/// Convert this array to given data type
	template<class T, qsizetype NDims = Vip::None>
	VipNDArrayType<T, NDims> convert() const;

	/// Copy the content of another array into this one
	bool import(const VipNDArray& other);

	/// Copy this array content into another already allocated array of possibly different data type.
	bool convert(VipNDArray& other) const;

	/// @brief Copy array content to destination buffer
	/// with given shape and strides.
	bool convert(void* dst, int dst_type, const VipNDArrayShape& shape, const VipNDArrayShape& strides) const
	{
		auto ar = VipNDArray::makeView(dst, dst_type, shape, strides);
		return this->convert(ar);
	}

	/// Returns true if the data type is arithmetic (integer or floating point types)
	bool isArithmetic() const noexcept { return vipIsArithmetic(dataType()); }
	/// Returns true if the data type is a signed/unsigned integer type
	bool isIntegral() const noexcept
	{
		return dataType() == QMetaType::Bool || dataType() == QMetaType::Char || dataType() == QMetaType::SChar || dataType() == QMetaType::UChar || dataType() == QMetaType::UShort ||
		       dataType() == QMetaType::Short || dataType() == QMetaType::UInt || dataType() == QMetaType::Int || dataType() == QMetaType::ULong || dataType() == QMetaType::Long ||
		       dataType() == QMetaType::ULongLong || dataType() == QMetaType::LongLong;
	}
	/// Returns true if the data type is complex (float or double)
	bool isComplex() const noexcept { return vipIsComplex(dataType()); }

	/// Returns true if the data type is VipRGB
	bool isRGB() const noexcept { return dataType() == qMetaTypeId<VipRGB>(); }

	/// Returns true if the data type is VipRGBf
	bool isRGBf() const noexcept { return dataType() == qMetaTypeId<VipRGBf>(); }

	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::Char)
	VipNDArray toInt8() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::UChar)
	VipNDArray toUInt8() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::Short)
	VipNDArray toInt16() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::UShort)
	VipNDArray toUInt16() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::Int)
	VipNDArray toInt32() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::UInt)
	VipNDArray toUInt32() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::LongLong)
	VipNDArray toInt64() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::ULongLong)
	VipNDArray toUInt64() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::Float)
	VipNDArray toFloat() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::Double)
	VipNDArray toDouble() const;
	/// Convenient function, equivalent to #VipNDArray::convert( qMetaTypeId<complex_f>())
	VipNDArray toComplexFloat() const;
	/// Convenient function, equivalent to #VipNDArray::convert( qMetaTypeId<complex_d>())
	VipNDArray toComplexDouble() const;
	/// Convenient function, equivalent to #VipNDArray::convert( QMetaType::String)
	VipNDArray toString() const;

	VipNDArray toReal() const;
	VipNDArray toImag() const;
	VipNDArray toArgument() const;
	VipNDArray toAmplitude() const;

	/// @brief Returns a hash value for this array.
	/// The hash value take into account the array bytes (or pixels for images),
	/// the array shape and data type. Null arrays always have a hash value of 0.
	size_t hashValue() const;

	/// Returns a view on a subpart of this array.
	/// If \a shape is empty, a view on the whole array array starting to \a pos is returned.
	/// This function takes care of boundary checks.
	VipNDArray mid(const VipNDArrayShape& pos, const VipNDArrayShape& shape = VipNDArrayShape()) const;

	/// Swap this array content with another
	void swap(VipNDArray& other) noexcept;

	/// Change this array shape without changing the data content.
	/// This only works if the array flat size does not change, and if the array is unstridded.
	/// Returns true on success, false otherwise.
	bool reshape(const VipNDArrayShape& new_shape);

	/// Resize this array into another one of possibly different data type.
	/// The \a type parameter specifies the interpolation used for resizing.
	/// An empty array cannot be resized.
	bool resize(VipNDArray& dst, Vip::InterpolationType type = Vip::NoInterpolation) const;
	/// Resize this array and return the result array.
	/// The \a type parameter specifies the interpolation used for resizing.
	/// An empty array cannot be resized.
	VipNDArray resize(const VipNDArrayShape& new_shape, Vip::InterpolationType type = Vip::NoInterpolation) const;
	/// Reset the array with a new shape. This will, if necessary, deallocate the previous data, reallocate a new data array with given shape
	/// and leave the internal data uninitialized.
	/// This function keeps the data type and, if possible, the handle type.
	/// Null arrays (with a null data type) and views cannot be reseted.
	bool reset(const VipNDArrayShape& new_shape);

	/// Reset the array with a new shape and type. This will, if necessary, deallocate the previous data, reallocate a new data array with given shape
	/// and leave the internal data uninitialized.
	/// Null arrays (with a null data type) and views cannot be reseted.
	bool reset(const VipNDArrayShape& new_shape, int data_type);

	/// Clear the array. Equivalent to setSharedHandle(vipNullHandle()).
	/// This is reimplemented in VipNDArrayType to keep a handle with the right data type.
	void clear() noexcept;

	/// Returns the value at \a position.
	/// \a position can be either a dynamic or static #VipHybridVector (see also #vipVector).
	template<class ShapeType>
	QVariant value(const ShapeType& position) const
	{
		return handle()->toVariant(position);
	}

	/// Returns the value at \a position.
	/// \a position can be either a dynamic or static #VipHybridVector (see also #vipvector).
	template<class ShapeType>
	void setValue(const ShapeType& position, const QVariant& val)
	{
		return handle()->fromVariant(position, val);
	}

	/// Returns the value at \a position.
	/// \a position can be either a dynamic or static #VipHybridVector (see also #vipvector).
	template<class ShapeType>
	QVariant operator()(const ShapeType& position) const
	{
		return value(position);
	}

	/// Returns true if the array is a view (it will never perform a deep copy of the data)
	VIP_ALWAYS_INLINE bool isView() const noexcept { return m_handle->handleType() == VipNDArrayHandle::View; }
	VipNDArrayShape viewStart() const noexcept;
	/// Returns the internal VipNDArrayHandle
	VIP_ALWAYS_INLINE const VipNDArrayHandle* handle() const noexcept { return m_handle.data(); }
	/// Returns the internal VipNDArrayHandle.
	VIP_ALWAYS_INLINE VipNDArrayHandle* handle() { return m_handle.data(); }
	/// Returns the internal VipNDArrayHandle
	VIP_ALWAYS_INLINE const VipNDArrayHandle* constHandle() const noexcept { return m_handle.data(); }

	/// Returns the internal VipNDArrayHandle
	VIP_ALWAYS_INLINE const VipSharedHandle& sharedHandle() const noexcept { return m_handle; }

	/// Detaches the array.
	/// If multiple arrays share the same #VipNDArrayHandle, performs a deep copy of the structure.
	VIP_ALWAYS_INLINE void detach() { m_handle.detach(); }

	/// Copy operator.
	/// This array will contain a new reference to \a other.
	VIP_ALWAYS_INLINE VipNDArray& operator=(const VipNDArray& other)
	{
		setSharedHandle(other.sharedHandle());
		return *this;
	}
	/// Move operator.
	VIP_ALWAYS_INLINE VipNDArray& operator=(VipNDArray&& other) noexcept
	{
		std::swap(m_handle, other.m_handle);
		return *this;
	}

	template<class Derived>
	VipNDArray& operator=(const VipNDArrayBase<Derived>& other)
	{
		const Derived& d = static_cast<const Derived&>(other);
		if (d.isEmpty()) {
			clear();
			return *this;
		}

		if (shape() == d.shape() && d.dataType() == dataType())
			d.convert(data(), dataType(), shape(), strides());
		else {
			*this = VipNDArray(d.dataType(), d.shape());
			if (!isEmpty() && !d.convert(data(), dataType(), shape(), strides()))
				clear();
		}
		return *this;
	}

	template<class T>
	typename std::enable_if<VipIsExpression<T>::value, VipNDArray&>::type operator=(const T& other);

	template<class T>
	VipNDArray& operator=(std::initializer_list<T> init)
	{
		using init_type = std::initializer_list<T>;
		VipNDArrayShape shape;
		detail::ProcessList<T*, init_type>::shape(shape, init);
		setSharedHandle(vipCreateArrayHandle<T>(shape));
		detail::ProcessList<T*, init_type>::process(static_cast<T*>(data()), 0, size(), init);
		return *this;
	}

	template<class T>
	VipNDArray& operator=(std::initializer_list<std::initializer_list<T>> init)
	{
		using init_type = std::initializer_list<std::initializer_list<T>>;
		VipNDArrayShape shape;
		detail::ProcessList<T*, init_type>::shape(shape, init);
		setSharedHandle(vipCreateArrayHandle<T>(shape));
		detail::ProcessList<T*, init_type>::process(static_cast<T*>(data()), 0, size(), init);
		return *this;
	}

	template<class T>
	VipNDArray& operator=(std::initializer_list<std::initializer_list<std::initializer_list<T>>> init)
	{
		using init_type = std::initializer_list<std::initializer_list<std::initializer_list<T>>>;
		VipNDArrayShape shape;
		detail::ProcessList<T*, init_type>::shape(shape, init);
		setSharedHandle(vipCreateArrayHandle<T>(shape));
		detail::ProcessList<T*, init_type>::process(static_cast<T*>(data()), 0, size(), init);
		return *this;
	}

	bool alias(const void*) const noexcept { return false; }

protected:
	/// Set the internal VipNDArrayHandle
	VIP_ALWAYS_INLINE void setSharedHandle(const VipSharedHandle& other) noexcept { m_handle = other; }

private:
	void import(const void* ptr, int data_type, const VipNDArrayShape& shape);

	VipSharedHandle m_handle;
};

/// Returns true is given array handle is null
inline bool vipIsNullArray(const VipNDArrayHandle* h) noexcept
{
	return h != vipNullHandlePtr();
}

/// Returns true is given array is null (ar.isNull() == true)
inline bool vipIsNullArray(const VipNDArray& ar) noexcept
{
	return vipIsNullArray(ar.handle());
}

template<class... T>
struct VipAllIntegers
{
	static constexpr bool value = (... && std::is_integral_v<T>);
};

/// \a VipNDArrayType is a #VipNDArray with a static data type and storing internally its data in a contiguous array.
/// It provides a STL container like interface.
template<class T, qsizetype NDims = Vip::None>
class VipNDArrayType : public VipNDArray
{

public:
	// type definitions
	typedef T value_type;
	typedef T* iterator;
	typedef const T* const_iterator;
	typedef std::reverse_iterator<iterator> reverse_iterator;
	typedef std::reverse_iterator<const_iterator> const_reverse_iterator;
	typedef T& reference;
	typedef const T& const_reference;
	typedef qsizetype size_type;
	typedef qsizetype difference_type;
	typedef VipNDArrayTypeView<T, NDims> view_type;
	typedef VipNDArrayType<T, NDims> this_type;

	static const qsizetype access_type = Vip::Flat | Vip::Position | Vip::Cwise;
	static const qsizetype ndims = NDims;

	using VipNDArray::shape;

	/// Default constructor, create an empty VipNDArrayType
	VipNDArrayType()
	  : VipNDArray(vipCreateArrayHandle<T>())
	{
	}

	VipNDArrayType(const VipSharedHandle& handle) noexcept
	  : VipNDArray(handle)
	{
		if (handle->dataType() != qMetaTypeId<T>() || handle->handleType() != VipNDArrayHandle::Standard)
			clear();
	}

	/// Construct from a VipNDArray
	VipNDArrayType(const VipNDArray& ar)
	  : VipNDArray(ar.dataType() == qMetaTypeId<T>() ? ar.dense() : ar.convert(qMetaTypeId<T>()).dense())
	{
	}
	/// Move constructor
	VipNDArrayType(VipNDArrayType&& other) noexcept
	  : VipNDArray(std::move(other))
	{
	}
	/// Copy constructor
	VipNDArrayType(const VipNDArrayType& other) noexcept
	  : VipNDArray(other)
	{
	}
	/// Copy constructor
	template<qsizetype ONDims>
	VipNDArrayType(const VipNDArrayType<T, ONDims>& ar)
	  : VipNDArray(ar)
	{
	}

	template<class Derived>
	VipNDArrayType(const VipNDArrayBase<Derived>& d)
	  : VipNDArray(d)
	{
	}

	/// Allocate the array with given \a shape
	VipNDArrayType(const VipNDArrayShape& shape)
	  : VipNDArray(vipCreateArrayHandle<T>(shape))
	{
	}

	/// Allocate the array with given \a shape and performs a deep copy of \a ptr
	VipNDArrayType(const T* ptr, const VipNDArrayShape& shape)
	  : VipNDArray(ptr, shape)
	{
	}

	/// Takes ownership of \a ptr. It will be deleted with delete[] or the custom deleter if not null.
	VipNDArrayType(T* ptr, const VipNDArrayShape& shape, const VipDeleteFunction& del)
	  : VipNDArray(ptr, shape, del)
	{
	}

	/// Allocate the array with given \a shape and inner stride and performs a deep copy of \a ptr
	VipNDArrayType(const T* ptr, qsizetype inner_stride, const VipNDArrayShape& shape)
	  : VipNDArray(vipCreateArrayHandle<T>(shape))
	{
		const T* end = ptr + size() * inner_stride;
		T* self = (T*)sharedHandle()->opaque;
		for (; ptr != end; ptr += inner_stride)
			*(self++) = *ptr;
	}

	template<class U>
	VipNDArrayType(const U& expression, std::enable_if_t<VipIsExpression<U>::value, void>* = nullptr);

	VipNDArrayType(std::initializer_list<T> init)
	  : VipNDArray(init)
	{
		static_assert((NDims == Vip::None) || (NDims == 1), "Invalid number of dimension");
	}
	VipNDArrayType(std::initializer_list<std::initializer_list<T>> init)
	  : VipNDArray(init)
	{
		static_assert((NDims == Vip::None) || (NDims == 2), "Invalid number of dimension");
	}
	VipNDArrayType(std::initializer_list<std::initializer_list<std::initializer_list<T>>> init)
	  : VipNDArray(init)
	{
		static_assert((NDims == Vip::None) || (NDims == 3), "Invalid number of dimension");
	}

	bool isUnstrided() const noexcept { return true; }

	/// Returns the data pointer
	VIP_ALWAYS_INLINE T* ptr() { return (T*)VipNDArray::data(); }
	/// Returns the data pointer
	VIP_ALWAYS_INLINE const T* ptr() const noexcept { return (const T*)VipNDArray::data(); }
	VIP_ALWAYS_INLINE const T* constPtr() const noexcept { return ptr(); }

	/// Returns the data pointer
	VIP_ALWAYS_INLINE T* data() { return static_cast<T*>(handle()->opaque); }
	/// Returns the data pointer
	VIP_ALWAYS_INLINE const T* data() const noexcept { return static_cast<const T*>(handle()->opaque); }
	VIP_ALWAYS_INLINE const T* constData() const noexcept { return static_cast<const T*>(handle()->opaque); }

	template<qsizetype D>
	VIP_ALWAYS_INLINE qsizetype flatIndex(const VipCoordinate<D>& c) const noexcept
	{
		VIP_ASSERT_DEBUG(c.size() == shapeCount());
		return vipFlatOffset<true>(strides(), c);
	}

	/// Returns the data pointer at a specific position
	template<qsizetype D>
	VIP_ALWAYS_INLINE T* ptr(const VipCoordinate<D>& c)
	{
		return ptr() + vipFlatOffset<(D > 0 && D == NDims)>(strides(), c);
	}
	/// Returns the data pointer at a specific position
	template<qsizetype D>
	VIP_ALWAYS_INLINE const T* ptr(const VipCoordinate<D>& c) const noexcept
	{
		return ptr() + vipFlatOffset<(D > 0 && D == NDims)>(strides(), c);
	}

	// Reimplement shape() and strides().
	// Use reinterpret_cast in order to return a const reference.
	// The reinterpret is in theory illegal, but always works in practice.
	VIP_ALWAYS_INLINE const VipCoordinate<NDims>& shape() const noexcept { return reinterpret_cast<const VipCoordinate<NDims>&>(VipNDArray::shape()); }
	VIP_ALWAYS_INLINE const VipCoordinate<NDims>& strides() const noexcept { return reinterpret_cast<const VipCoordinate<NDims>&>(VipNDArray::strides()); }

	// Alpha support

	bool hasAlpha() const noexcept
	{
		static_assert(VipIsRgb_v<T>);
		return handle()->hasAlpha;
	}
	void setHasAlpha(bool ha)
	{
		static_assert(VipIsRgb_v<T>);
		return handle()->hasAlpha = ha;
	}

	// Iterator support

	auto begin() { return ptr(); }
	auto begin() const noexcept { return ptr(); }
	auto cbegin() const noexcept { return ptr(); }
	auto end() { return ptr() + size(); }
	auto end() const noexcept { return ptr() + size(); }
	auto cend() const noexcept { return ptr() + size(); }

	auto rbegin() { return reverse_iterator(end()); }
	auto rbegin() const noexcept { return const_reverse_iterator(end()); }
	auto crbegin() const noexcept { return const_reverse_iterator(end()); }
	auto rend() { return reverse_iterator(begin()); }
	auto rend() const noexcept { return const_reverse_iterator(begin()); }
	auto crend() const noexcept { return const_reverse_iterator(begin()); }

	/// Returns a const reference of the data at given \a position
	template<qsizetype D>
	VIP_ALWAYS_INLINE const_reference operator()(const VipCoordinate<D>& c) const noexcept
	{
		return *ptr(c);
	}
	template<qsizetype D>
	VIP_ALWAYS_INLINE reference operator()(const VipCoordinate<D>& c)
	{
		return *ptr(c);
	}

	template<class... Coords, std::enable_if_t<VipIsAllIntegers<Coords...>::value, int> = 0>
	VIP_ALWAYS_INLINE const_reference operator()(Coords... coords) const noexcept
	{
		return *ptr(vipVector(coords...));
	}
	template<class... Coords, std::enable_if_t<VipIsAllIntegers<Coords...>::value, int> = 0>
	VIP_ALWAYS_INLINE reference operator()(Coords... coords) noexcept
	{
		return *ptr(vipVector(coords...));
	}

	/// Flat access operator
	VIP_ALWAYS_INLINE T& operator[](qsizetype index) { return ptr()[index]; }
	VIP_ALWAYS_INLINE const T& operator[](qsizetype index) const noexcept { return ptr()[index]; }

	bool reset(const VipNDArrayShape& shape)
	{
		setSharedHandle(vipCreateArrayHandle<T>(shape));
		return true;
	}
	bool reset(const T* ptr, const VipNDArrayShape& shape)
	{
		import(ptr, qMetaTypeId<T>(), shape);
		return true;
	}

	/// Copy operator
	VipNDArrayType& operator=(const VipNDArray& other)
	{
		VipNDArray::operator=(other.convert(qMetaTypeId<T>()).dense());
		return *this;
	}

	/// Copy operator
	VipNDArrayType& operator=(const VipNDArrayType& other)
	{
		VipNDArray::operator=(other);
		return *this;
	}
	/// Move operator
	VipNDArrayType& operator=(VipNDArrayType&& other) noexcept
	{
		static_cast<VipNDArray&>(*this) = std::move(other);
		return *this;
	}

	template<class Derived>
	VipNDArrayType& operator=(const VipNDArrayBase<Derived>& other)
	{
		static_cast<VipNDArray&>(*this) = (other);
		return *this;
	}

	template<class U>
	typename std::enable_if<VipIsExpression<U>::value, VipNDArrayType<T, NDims>&>::type operator=(const U& other);

	VipNDArrayType& operator=(std::initializer_list<T> init)
	{
		static_assert((NDims == Vip::None) || (NDims == 1), "Invalid number of dimension");
		static_cast<VipNDArray&>(*this) = init;
		return *this;
	}
	VipNDArrayType& operator=(std::initializer_list<std::initializer_list<T>> init)
	{
		static_assert((NDims == Vip::None) || (NDims == 2), "Invalid number of dimension");
		static_cast<VipNDArray&>(*this) = init;
		return *this;
	}
	VipNDArrayType& operator=(std::initializer_list<std::initializer_list<std::initializer_list<T>>> init)
	{
		static_assert((NDims == Vip::None) || (NDims == 3), "Invalid number of dimension");
		static_cast<VipNDArray&>(*this) = init;
		return *this;
	}
};

template<class T, qsizetype NDims>
VipNDArrayType<T, NDims> VipNDArray::convert() const
{
	return VipNDArrayType<T, NDims>(convert(qMetaTypeId<T>()));
}

/// \a VipNDArrayTypeView is a view on a #VipNDArray with a static data type and storing internally its data in a contiguous array.
/// It provides a STL container like interface.
///
/// Note that VipNDArrayTypeView breaks the Copy On Write rule and always works on the pointer or VipNDArray given in the constructor,
/// regardless of the reference counting.
///
/// Since the view might have non regular strides, the iterator type is different than #VipNDArrayType and is slightly slower.
template<class T, qsizetype NDims = Vip::None>
class VipNDArrayTypeView : public VipNDArray
{
	VIP_ALWAYS_INLINE const void* _p() const noexcept { return static_cast<const detail::ViewHandle*>(constHandle())->ptr; }

public:
	using value_type = T;
	using reference = T&;
	using const_reference = const T&;
	using size_type = qsizetype;
	using iterator = VipNDSubArrayIterator<T, NDims>;
	using const_iterator = VipNDSubArrayConstIterator<T, NDims>;
	using reverse_iterator = std::reverse_iterator<iterator>;
	using const_reverse_iterator = std::reverse_iterator<const_iterator>;
	static constexpr qsizetype access_type = Vip::Flat | Vip::Position | Vip::Cwise;
	static constexpr qsizetype ndims = NDims;

	using VipNDArray::shape;

	VipNDArrayTypeView() noexcept
	  : VipNDArray()
	{
	}
	VipNDArrayTypeView(const VipNDArray& ar)
	  : VipNDArray()
	{
		if (!importArray(ar))
			setSharedHandle(vipNullHandle());
	}
	VipNDArrayTypeView(const VipNDArrayTypeView& other) noexcept
	  : VipNDArray(other)
	{
	}
	VipNDArrayTypeView(VipNDArrayTypeView&& other) noexcept
	  : VipNDArray(std::move(other))
	{
	}

	template<class Derived>
	VipNDArrayTypeView(const VipNDArrayBase<Derived>& other)
	  : VipNDArray()
	{
		const Derived& d = static_cast<const Derived&>(other);
		if (d.dataType() != qMetaTypeId<T>())
			return;
		setSharedHandle(VipNDArray::makeView(d.data(), d.dataType(), d.shape(), d.strides()));
	}

	VipNDArrayTypeView(T* ptr, const VipNDArrayShape& shape)
	  : VipNDArray()
	{
		setSharedHandle(VipNDArray::makeView(ptr, shape).sharedHandle());
	}
	VipNDArrayTypeView(T* ptr, const VipNDArrayShape& shape, const VipNDArrayShape& strides)
	  : VipNDArray()
	{
		setSharedHandle(VipNDArray::makeView(ptr, shape, strides).sharedHandle());
	}

	VipNDArrayTypeView(const QImage& img)
	  : VipNDArray()
	{
		if constexpr (VipIsRGB_v<T>) {
			if (!img.isNull()) {
				const_cast<QImage&>(img) = img.convertToFormat(QImage::Format_ARGB32);
				setSharedHandle(VipNDArray::makeView((VipRGB*)(const_cast<QImage&>(img).bits()), vipVector(img.height(), img.width())).sharedHandle());
			}
		}
	}

	VipNDArrayTypeView& importImage(QImage& img)
	{
		if constexpr (VipIsRGB_v<T>) {
			img = img.convertToFormat(QImage::Format_ARGB32);
			setSharedHandle(VipNDArray::makeView((VipRGB*)(img.bits()), vipVector(img.height(), img.width())).sharedHandle());
		}
		return *this;
	}

	bool reset(const VipNDArray& ar) { return importArray(ar); }
	bool reset(T* ptr, const VipNDArrayShape& shape)
	{
		setSharedHandle(VipNDArray::makeView(ptr, shape).sharedHandle());
		return true;
	}
	bool reset(T* ptr, const VipNDArrayShape& shape, const VipNDArrayShape& strides)
	{
		setSharedHandle(VipNDArray::makeView(ptr, shape, strides).sharedHandle());
		return true;
	}

	// Alpha support

	bool hasAlpha() const noexcept
	{
		static_assert(VipIsRgb_v<T>);
		return handle()->hasAlpha;
	}

	VIP_ALWAYS_INLINE T* ptr() { return static_cast<T*>(const_cast<void*>(_p())); }
	VIP_ALWAYS_INLINE const T* ptr() const noexcept { return static_cast<const T*>(_p()); }
	VIP_ALWAYS_INLINE const T* constPtr() const noexcept { return static_cast<const T*>(_p()); }

	/// Returns the data pointer
	VIP_ALWAYS_INLINE T* data() { return ptr(); }
	/// Returns the data pointer
	VIP_ALWAYS_INLINE const T* data() const noexcept { return ptr(); }
	VIP_ALWAYS_INLINE const T* constData() const noexcept { return ptr(); }

	// Reimplement shape() and strides(), by value rather than by reinterpreting the
	// representation: the dynamic vector the base returns and the fixed size one
	// asked for here are two distinct classes with two layouts, and they coincide
	// only when NDims is the default.
	VIP_ALWAYS_INLINE VipCoordinate<NDims> shape() const noexcept { return VipCoordinate<NDims>(VipNDArray::shape()); }
	VIP_ALWAYS_INLINE VipCoordinate<NDims> strides() const noexcept { return VipCoordinate<NDims>(VipNDArray::strides()); }

	template<qsizetype D>
	VIP_ALWAYS_INLINE qsizetype flatIndex(const VipCoordinate<D>& c) const noexcept
	{
		VIP_ASSERT_DEBUG(c.size() == shapeCount());
		return vipFlatOffset<false>(strides(), c);
	}

	template<qsizetype D>
	VIP_ALWAYS_INLINE T* ptr(const VipCoordinate<D>& c)
	{
		return ptr() + vipFlatOffset<false>(strides(), c);
	}
	template<qsizetype D>
	VIP_ALWAYS_INLINE const T* ptr(const VipCoordinate<D>& c) const noexcept
	{
		return ptr() + vipFlatOffset<false>(strides(), c);
	}

	template<qsizetype D>
	VIP_ALWAYS_INLINE const T& operator()(const VipCoordinate<D>& position) const noexcept
	{
		return *ptr(position);
	}
	template<qsizetype D>
	VIP_ALWAYS_INLINE T& operator()(const VipCoordinate<D>& position)
	{
		return *ptr(position);
	}

	template<class... Coords, std::enable_if_t<VipIsAllIntegers<Coords...>::value, int> = 0>
	VIP_ALWAYS_INLINE const_reference operator()(Coords... coords) const noexcept
	{
		return *ptr(vipVector(coords...));
	}
	template<class... Coords, std::enable_if_t<VipIsAllIntegers<Coords...>::value, int> = 0>
	VIP_ALWAYS_INLINE reference operator()(Coords... coords) noexcept
	{
		return *ptr(vipVector(coords...));
	}

	/// Flat access operator.
	/// Be aware of unwanted consequences when used on strided views!
	T& operator[](qsizetype index) { return ptr()[index]; }
	const T& operator[](qsizetype index) const noexcept { return ptr()[index]; }

	iterator begin() { return iterator(shape(), strides(), ptr(), size()); }
	const_iterator begin() const noexcept { return const_iterator(shape(), strides(), ptr(), size()); }
	const_iterator cbegin() const noexcept { return const_iterator(shape(), strides(), ptr(), size()); }
	iterator end() { return iterator(shape(), strides(), ptr(), size(), size()); }
	const_iterator end() const noexcept { return const_iterator(shape(), strides(), ptr(), size(), size()); }
	const_iterator cend() const noexcept { return const_iterator(shape(), strides(), ptr(), size(), size()); }

	reverse_iterator rbegin() { return reverse_iterator(end()); }
	const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
	const_reverse_iterator crbegin() const noexcept { return const_reverse_iterator(end()); }
	reverse_iterator rend() { return reverse_iterator(begin()); }
	const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }
	const_reverse_iterator crend() const noexcept { return const_reverse_iterator(begin()); }

	VipNDArrayTypeView& operator=(const VipNDArray& other)
	{
		// Copy other's content to this array data
		if (!import(other))
			setSharedHandle(vipNullHandle());
		return *this;
	}

	template<class Derived>
	VipNDArrayTypeView& operator=(const VipNDArrayBase<Derived>& other)
	{
		const Derived& d = static_cast<const Derived&>(other);
		if (d.isEmpty()) {
			clear();
			return *this;
		}

		if (!d.convert(ptr(), dataType(), shape(), strides()))
			clear();

		return *this;
	}

	template<class U>
	typename std::enable_if<VipIsExpression<U>::value, VipNDArrayTypeView<T, NDims>&>::type operator=(const U& other);

protected:
	bool importArray(const VipNDArray& other)
	{
		if (other.dataType() != qMetaTypeId<T>())
			return false; // wrong data type
		setSharedHandle(VipNDArray::makeView(other).sharedHandle());
		return true;
	}
};

template<class T, qsizetype NDims = Vip::None>
class VipArrayView : public VipNDArrayBase<VipArrayView<T, NDims>>
{
	T* d_ptr = nullptr;
	qsizetype d_size = 0;
	qsizetype d_unstrided = 0;
	VipCoordinate<NDims> d_shape;
	VipCoordinate<NDims> d_strides;

public:
	using value_type = T;
	using reference = T&;
	using const_reference = const T&;
	using size_type = qsizetype;
	using iterator = VipNDSubArrayIterator<T, NDims>;
	using const_iterator = VipNDSubArrayConstIterator<T, NDims>;
	using reverse_iterator = std::reverse_iterator<iterator>;
	using const_reverse_iterator = std::reverse_iterator<const_iterator>;
	static constexpr qsizetype access_type = Vip::Flat | Vip::Position | Vip::Cwise;
	static constexpr qsizetype ndims = NDims;

	VipArrayView() noexcept = default;
	VipArrayView(const VipArrayView& ar) noexcept = default;
	VipArrayView(VipArrayView&& ar) noexcept = default;
	template<class D>
	VipArrayView(const VipNDArrayBase<D>& ar) noexcept
	{
		const D& d = static_cast<const D&>(ar);
		if (d.dataType() == qMetaTypeId<T>() && (NDims == -1 || NDims == d.shape().size())) {
			d_ptr = (T*)d.data();
			d_size = d.size();
			d_shape = d.shape();
			d_strides = d.strides();
			d_unstrided = d.isUnstrided();
		}
	}
	template<qsizetype N>
	VipArrayView(T* ptr, const VipCoordinate<N>& shape)
	  : d_ptr(ptr)
	{
		if (NDims == -1 || NDims == shape.size()) {
			d_shape = shape;
			d_size = vipComputeDefaultStrides<Vip::FirstMajor>(shape, d_strides);
			d_unstrided = 1;
		}
		else
			d_ptr = nullptr;
	}
	template<qsizetype N>
	VipArrayView(T* ptr, const VipCoordinate<N>& shape, const VipCoordinate<N>& strides)
	  : d_ptr(ptr)
	{
		if (NDims == -1 || NDims == shape.size()) {
			d_shape = shape;
			d_strides = strides;
			bool unstrided;
			d_size = vipShapeToSize(shape, strides, &unstrided);
			d_unstrided = unstrided;
		}
		else
			d_ptr = nullptr;
	}

	VipArrayView(const QImage& img)
	{
		if constexpr (VipIsRGB_v<T> && (NDims == -1 || NDims == 2)) {
			if (!img.isNull() && img.format() == QImage::Format_ARGB32) {
				d_ptr = (VipRGB*)img.bits();
				d_shape = vipVector(img.height(), img.width());
				d_strides = vipVector(img.width(), 1);
				d_size = img.width() * img.height();
				d_unstrided = 1;
			}
		}
	}

	template<qsizetype N>
	bool reset(T* ptr, const VipCoordinate<N>& shape)
	{
		if (NDims == -1 || NDims == shape.size()) {
			d_ptr = ptr;
			d_shape = shape;
			d_size = vipComputeDefaultStrides<Vip::FirstMajor>(shape, d_strides);
			d_unstrided = 1;
			return true;
		}
		return false;
	}
	template<qsizetype N>
	bool reset(T* ptr, const VipCoordinate<N>& shape, const VipCoordinate<N>& strides)
	{
		if (NDims == -1 || NDims == shape.size()) {
			d_ptr = ptr;
			d_shape = shape;
			d_strides = strides;
			bool unstrided;
			d_size = vipShapeToSize(shape, strides, &unstrided);
			d_unstrided = unstrided;
			return true;
		}
		return false;
	}

	void clear() noexcept
	{
		d_ptr = nullptr;
		d_size = 0;
		d_unstrided = 0;
	}

	VIP_ALWAYS_INLINE T* ptr() noexcept { return d_ptr; }
	VIP_ALWAYS_INLINE const T* ptr() const noexcept { return d_ptr; }
	VIP_ALWAYS_INLINE const T* constPtr() const noexcept { return d_ptr; }
	VIP_ALWAYS_INLINE T* data() noexcept { return d_ptr; }
	VIP_ALWAYS_INLINE const T* data() const noexcept { return d_ptr; }
	VIP_ALWAYS_INLINE const T* constData() const noexcept { return d_ptr; }

	VIP_ALWAYS_INLINE auto size() const noexcept { return d_size; }
	VIP_ALWAYS_INLINE bool isEmpty() const noexcept { return d_size == 0; }
	VIP_ALWAYS_INLINE bool isUnstrided() const noexcept { return d_unstrided == 1; }
	VIP_ALWAYS_INLINE auto dataType() const noexcept { return qMetaTypeId<T>(); }
	VIP_ALWAYS_INLINE auto shapeCount() const noexcept { return d_shape.size(); }
	VIP_ALWAYS_INLINE const VipCoordinate<NDims>& shape() const noexcept { return d_shape; }
	VIP_ALWAYS_INLINE const VipCoordinate<NDims>& strides() const noexcept { return d_strides; }

	VIP_ALWAYS_INLINE auto shape(qsizetype i) const noexcept { return d_shape[i]; }
	VIP_ALWAYS_INLINE auto stride(qsizetype i) const noexcept { return d_strides[i]; }

	template<qsizetype D>
	VIP_ALWAYS_INLINE qsizetype flatIndex(const VipCoordinate<D>& c) const noexcept
	{
		VIP_ASSERT_DEBUG(c.size() == shapeCount());
		return vipFlatOffset<false>(d_strides, c);
	}

	template<qsizetype D>
	VIP_ALWAYS_INLINE T* ptr(const VipCoordinate<D>& c) noexcept
	{
		return ptr() + vipFlatOffset<false>(d_strides, c);
	}
	template<qsizetype D>
	VIP_ALWAYS_INLINE const T* ptr(const VipCoordinate<D>& c) const noexcept
	{
		return ptr() + vipFlatOffset<false>(d_strides, c);
	}

	template<qsizetype D>
	VIP_ALWAYS_INLINE const T& operator()(const VipCoordinate<D>& position) const noexcept
	{
		return *ptr(position);
	}
	template<qsizetype D>
	VIP_ALWAYS_INLINE T& operator()(const VipCoordinate<D>& position) noexcept
	{
		return *ptr(position);
	}

	template<class... Coords, std::enable_if_t<VipIsAllIntegers<Coords...>::value, int> = 0>
	VIP_ALWAYS_INLINE const_reference operator()(Coords... coords) const noexcept
	{
		return *ptr(vipVector(coords...));
	}
	template<class... Coords, std::enable_if_t<VipIsAllIntegers<Coords...>::value, int> = 0>
	VIP_ALWAYS_INLINE reference operator()(Coords... coords) noexcept
	{
		return *ptr(vipVector(coords...));
	}

	/// Flat access operator.
	/// Be aware of unwanted consequences when used on strided views!
	VIP_ALWAYS_INLINE T& operator[](qsizetype index) noexcept { return d_ptr[index]; }
	VIP_ALWAYS_INLINE const T& operator[](qsizetype index) const noexcept { return d_ptr[index]; }

	iterator begin() noexcept { return iterator(shape(), strides(), ptr(), size()); }
	const_iterator begin() const noexcept { return const_iterator(shape(), strides(), ptr(), size()); }
	const_iterator cbegin() const noexcept { return const_iterator(shape(), strides(), ptr(), size()); }
	iterator end() noexcept { return iterator(shape(), strides(), ptr(), size(), size()); }
	const_iterator end() const noexcept { return const_iterator(shape(), strides(), ptr(), size(), size()); }
	const_iterator cend() const noexcept { return const_iterator(shape(), strides(), ptr(), size(), size()); }

	reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
	const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
	const_reverse_iterator crbegin() const noexcept { return const_reverse_iterator(end()); }
	reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
	const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }
	const_reverse_iterator crend() const noexcept { return const_reverse_iterator(begin()); }

	void swap(VipArrayView& other) noexcept
	{
		std::swap(d_ptr, other.d_ptr);
		std::swap(d_shape, other.d_shape);
		std::swap(d_strides, other.d_strides);
		std::swap(d_size, other.d_size);
		std::swap(d_unstrided, other.d_unstrided);
	}

	/// @brief Copy array content to destination buffer
	/// with given shape and strides.
	bool convert(void* dst, int dst_type, const VipNDArrayShape& shape, const VipNDArrayShape& strides) const
	{
		qsizetype out_size = vipCumMultiply(shape);
		if (out_size != d_size)
			return false;

		if (dst_type == qMetaTypeId<T>())
			return vipArrayTransform(d_ptr, d_shape, d_strides, (T*)dst, shape, strides, VipNullTransform{});
		return detail::convert(d_ptr, qMetaTypeId<T>(), d_shape, d_strides, dst, dst_type, shape, strides);
	}

	VipNDArray toArray() const
	{
		VipNDArrayTypeView<T, NDims> ret(d_ptr, d_shape, d_strides);
		return ret;
	}

	bool alias(const void* p) const noexcept { return (char*)p >= (char*)d_ptr && (char*)p < (char*)ptr(d_shape); }

	template<class Derived>
	VipArrayView& operator=(const VipNDArrayBase<Derived>& other)
	{
		const Derived& d = static_cast<const Derived&>(other);
		if (d.isEmpty()) {
			clear();
			return *this;
		}

		if (!d.convert(ptr(), dataType(), shape(), strides()))
			clear();
		return *this;
	}

	template<class U>
	typename std::enable_if<VipIsExpression<U>::value, VipArrayView&>::type operator=(const U& other);
};

Q_DECLARE_METATYPE(VipNDArray);

VIP_DATA_TYPE_EXPORT VipNDArray vipToArray(const QImage& img);

/// Returns the higher level type between \a t1 and \a t2.
/// Higher level usually means which type should be use in a numerical operation. For instance, when multiplying an integer with
/// a floating point value, the result should be a floating point value. This also means that a complex type (#complex_f or #complex_d)
/// will always superseed any other numeric type.
///
/// For non numeric/complex types, this function returns the type with the biggest size using QMetaType(type).sizeOf().
///
/// This function returns 0 if \a t1 is not convertible to \a t2 AND \a t2 not convertible to \a t1 (incompatible type).
VIP_DATA_TYPE_EXPORT int vipHigherArrayType(int t1, int t2);
/// Returns the higher level type among given VipNDArray.
/// Higher level usually means which type should be use in a numerical operation. For instance, when multiplying an integer with
/// a floating point value, the result should be a floating point value. This also means that a complex type (#complex_f or #complex_d)
/// will always superseed any other numeric type.
///
/// For non numeric/complex types, this function returns the type with the biggest size using QMetaType(type).sizeOf().
///
/// This function returns 0 if at least one data type is not compatible (or convertible) with the others.
VIP_DATA_TYPE_EXPORT int vipHigherArrayType(const QVector<VipNDArray>& in);
/// Returns the higher level type among \a possible_types that type can be converted to.
/// If several types within \a possible_types are higher than \a type, this function returns the one which is just above \a type.
/// Returns 0 if \a type cannot be converted to any data type within \a possible_types.
VIP_DATA_TYPE_EXPORT int vipHigherArrayType(int type, const QList<int>& possible_types);
/// Returns the higher level type among \a possible_types thaht array data types can be converted to.
/// This function first retrieve the higher level type within \a in, and then uses #vipHigherArrayType(int type, const QList<int> & possible_types)
/// to find the right type.
VIP_DATA_TYPE_EXPORT int vipHigherArrayType(const QVector<VipNDArray>& in, const QList<int>& possible_types);

VIP_DATA_TYPE_EXPORT bool vipConvertToHigherType(const QVector<VipNDArray>& in, QVector<VipNDArray>& out);
VIP_DATA_TYPE_EXPORT bool vipConvertToType(const QVector<VipNDArray>& in, QVector<VipNDArray>& out, int dtype);
VIP_DATA_TYPE_EXPORT QVector<VipNDArray> vipConvertToHigherType(const QVector<VipNDArray>& in);

VIP_DATA_TYPE_EXPORT bool vipConvertToHigherType(const QVector<VipNDArray>& in, QVector<VipNDArray>& out, const QList<int>& possible_types);
VIP_DATA_TYPE_EXPORT QVector<VipNDArray> vipConvertToHigherType(const QVector<VipNDArray>& in, const QList<int>& possible_types);

VIP_DATA_TYPE_EXPORT bool vipApplyDeformation(const VipNDArray& in, const QPointF* deformation, VipNDArray& out, const QVariant& background);

#include "VipEval.h"

template<class T>
VipNDArray::VipNDArray(const T& expression, typename std::enable_if<VipIsExpression<T>::value, void>::type*)
  : VipNDArray()
{
	if (!vipEvalResetDst(*this, expression))
		clear();
}
template<class T>
typename std::enable_if<VipIsExpression<T>::value, VipNDArray&>::type VipNDArray::operator=(const T& other)
{
	// Detach and protect
	detach();
	auto handle = this->sharedHandle();

	if (!vipEvalResetDst(*this, other))
		clear();
	return *this;
}

template<class U, qsizetype NDims>
template<class T>
VipNDArrayType<U, NDims>::VipNDArrayType(const T& expression, std::enable_if_t<VipIsExpression<T>::value, void>*)
  : VipNDArray()
{
	if (reset(expression.shape()))
		if (!vipEval(*this, expression))
			clear();
}

template<class U, qsizetype NDims>
template<class T>
typename std::enable_if<VipIsExpression<T>::value, VipNDArrayType<U, NDims>&>::type VipNDArrayType<U, NDims>::operator=(const T& other)
{
	const VipNDArrayShape sh = other.shape();

	// Detach and protect
	detach();
	auto handle = this->sharedHandle();

	if (sh != shape()) {
		if (!reset(sh)) {
			clear();
			return *this;
		}
	}
	if (!vipEval(*this, other)) {
		clear();
	}
	return *this;
}

template<class U, qsizetype NDims>
template<class T>
typename std::enable_if<VipIsExpression<T>::value, VipNDArrayTypeView<U, NDims>&>::type VipNDArrayTypeView<U, NDims>::operator=(const T& other)
{
	const VipNDArrayShape sh = other.shape();
	if (sh != shape()) {
		clear();
		return *this;
	}
	if (!vipEval(*this, other)) {
		clear();
	}
	return *this;
}

template<class U, qsizetype NDims>
template<class T>
typename std::enable_if<VipIsExpression<T>::value, VipArrayView<U, NDims>&>::type VipArrayView<U, NDims>::operator=(const T& other)
{
	if (other.shape() != shape()) {
		clear();
		return *this;
	}
	if (!vipEval(*this, other)) {
		clear();
	}
	return *this;
}

/// @}
// end DataType

#endif
