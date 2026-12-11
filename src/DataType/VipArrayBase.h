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

#ifndef VIP_ARRAY_BASE_H
#define VIP_ARRAY_BASE_H

#include <type_traits>

#include <QSharedDataPointer>
#include <QTextStream>
#include <QVariant>
#include <QIODevice>

#include "VipConfig.h"
#include "VipHybridVector.h"
#include "VipInternalConvert.h"
#include "VipIterator.h"
#include "VipLongDouble.h"
#include "VipRgb.h"
#include "VipUtils.h"
#include "VipHash.h"

namespace Vip
{
	/// Interpolation type for #VipNDArray::resize function and #vipTransform
	enum InterpolationType
	{
		NoInterpolation,     //! No interpolation
		LinearInterpolation, //! Linear interpolation
		CubicInterpolation   //! Cubic interpolation
	};

	/// Data access type for VipNDArray inheriting classes and functors
	enum AccessType
	{
		Flat = 0x01,	 //! access by flat position with operator[](qsizetype index)
		Position = 0x02, //! access by N-D position with operator()(const VectorType & pos)
		Cwise = 0x04	 //! access by N-D position with operator()(const VectorType & pos) without aliasing issue:
				 // an expression can contain the same array on the left and right operands without unwanted behavior.
	};
}

/// Custom deleter for VipNDArrayHandle
using VipDeleteFunction = std::function<void(void*)>;

struct VipNDArrayHandle;

namespace detail
{

	/// Very base class for all ND arrays and functor expressions
	struct NullOperand
	{
		using value_type = NullType;
		static constexpr qsizetype access_type = 0;
		auto dataType() const noexcept { return 0; }
		auto shape() const noexcept { return VipNDArrayShape{}; }
		bool isEmpty() const { return true; }
		bool isUnstrided() const { return true; }
	};

	/// Base class for functor expressions
	struct BaseExpression : NullOperand
	{
	};

	/// Very base class for reduction algorithms
	struct BaseReductor
	{
	};

	VIP_DATA_TYPE_EXPORT VipNDArrayHandle* _vip_internalNullHandlePtr() noexcept;
}

struct VipArrayBase : public detail::NullOperand
{
};

/// @brief Base class for array-like classes (VipNDArray and VipStaticNDArray).
/// Uses CRTP.
template<class Derived>
struct VipNDArrayBase : public VipArrayBase
{
};

/// Check whether template parameter is a functor expression
template<class T>
struct VipIsExpression
{
	static const bool value = std::is_base_of<detail::BaseExpression, T>::value;
};

/// Check whether template parameter is a reduction algorithm
template<class T>
struct VipIsReductor
{
	static const bool value = std::is_base_of<detail::BaseReductor, T>::value;
};

/// Returns the global NullHandle pointer
inline const VipNDArrayHandle* vipNullHandlePtr() noexcept
{
	static VipNDArrayHandle* h = detail::_vip_internalNullHandlePtr();
	return h;
}

/// Returns true if given metatype is arithmetic
VIP_DATA_TYPE_EXPORT bool vipIsArithmetic(int data_type) noexcept;
/// Returns true if given metatype is a complex number (either complex_d or complex_f)
VIP_DATA_TYPE_EXPORT bool vipIsComplex(int data_type) noexcept;
/// Returns true if metatype \a from can be converted to \a to using the internal cast function
VIP_DATA_TYPE_EXPORT bool vipCanConvertStdTypes(int from, int to) noexcept;
/// Returns true if metatype \a from can be converted to \a to based on QVariant::canConvert
VIP_DATA_TYPE_EXPORT bool vipCanConvert(int from, int to);

/// VipNDArrayHandle is the base structure used by #VipNDArray, and provides an abstract interface to manipulate N-dimensions arrays.
/// Since #VipNDArray uses Copy On Write (COW), VipNDArrayHandle is a shared data structure.
struct VIP_DATA_TYPE_EXPORT VipNDArrayHandle : public QSharedData
{
	/// The VipNDArrayHandle type, as returned by #VipNDArrayHandle::handleType.
	/// We use high values to avoid overlappings with Qt meta type ids.
	enum HandleType
	{
		Null = 10000,
		Standard,
		MultiArray,
		View,
		User = 10010,
	};

	// The array shape
	VipNDArrayShape shape;
	// the array strides
	VipNDArrayShape strides;
	// the array flat size
	qsizetype size = 0;
	// the array data
	void* opaque = nullptr;
	// custom deleter function, only used with StdHandle
	VipDeleteFunction deleter;
	// For VipRGB type only specify if this image has non opaque pixels
	bool hasAlpha = true;

	VipNDArrayHandle() noexcept;
	/// Destructor.
	///  Should destroy the underlying opaque data (if any)
	virtual ~VipNDArrayHandle() noexcept {}

	/// Returns the handle type (one of HandleType enum)
	virtual int handleType() const = 0;
	/// Returns a copy of this handle, copying the internal data
	virtual VipNDArrayHandle* copy() const = 0;
	/// Returns the data pointer at given position.
	///  This function should only return a non nullptr value if the array is based on a dynamic flat array.
	virtual void* dataPointer(const VipNDArrayShape&) const = 0;
	/// Realloc the data with a new shape.
	/// Returns false and leaves the handle untouched if the allocation fails.
	virtual bool realloc(const VipNDArrayShape&) = 0;
	/// Tell whether this handle must release its buffer. A handle built on a
	/// pointer somebody else owns is told once, at construction.
	virtual void setOwnsData(bool) {}
	/// Change the shape of the array without touching to the data
	virtual bool reshape(const VipNDArrayShape& new_shape) = 0;

	/// Retruns the new opaque value for given pos. With standard dense array this is equivalent to advancing to data pointer by an offset.
	virtual void* opaqueForPos(void* op, const VipNDArrayShape& // pos
	) const
	{
		return op;
	}

	/// Returns the data type name (like "int" or "double")
	virtual const char* dataName() const = 0;
	/// Returns the pixel data size (returns 4 for integer 32bits, 8 for double type, etc.)
	virtual qsizetype dataSize() const = 0;
	/// Returns the pixel data type (like QMetaType::Int or qMetaTypeId<complex_f>())
	virtual int dataType() const = 0;

	/// Returns true if this handle can export its data into an array of given pixel type.
	virtual bool canExport(int type) const = 0;
	/// Returns true if this handle can import into its data from an array of given pixel type.
	virtual bool canImport(int type) const = 0;

	/// @brief Returns a hash value for internal bytes
	virtual size_t hashValue() const = 0;

	/// Export this handle data into another one.
	///  \param this_shape shape of the data block to export
	///  \param this_start start position of the data block to export
	///  \param dst destination handle
	///  \param dst_shape destination block shape
	///  \param dst_start destination block start position
	///  \return true on success, false otherwise
	virtual bool exportData(const VipNDArrayShape& this_start,
				const VipNDArrayShape& this_shape,
				VipNDArrayHandle* dst,
				const VipNDArrayShape& dst_start,
				const VipNDArrayShape& dst_shape) const = 0;

	/// Import a block of data from another handle.
	///  \param this_shape shape of the destination data block
	///  \param this_start start position of the destination data block
	///  \param src source handle
	///  \param src_shape source block shape
	///  \param src_start source block start position
	///  \return true on success, false otherwise
	virtual bool importData(const VipNDArrayShape& this_start,
				const VipNDArrayShape& this_shape,
				const VipNDArrayHandle* src,
				const VipNDArrayShape& src_shape,
				const VipNDArrayShape& src_start) = 0;

	/// Fill a subpart of the array with given value.
	///  You do not need to check boundaries.
	///  Returns true on success, false otherwise
	virtual bool fill(const VipNDArrayShape& start, const VipNDArrayShape& shape, const QVariant&) = 0;
	/// Returns the pixel data at given position
	virtual QVariant toVariant(const VipNDArrayShape& sh) const = 0;
	/// Set the pixel data at given position
	virtual void fromVariant(const VipNDArrayShape& sh, const QVariant& val) = 0;
	/// Save a subpart of the data in a QDataStream.
	///  Only the raw data needs to be saved, not the shape or strides.
	///  You do not need to check boundaries.
	virtual QDataStream& ostream(const VipNDArrayShape& start, const VipNDArrayShape& shape, QDataStream&) const = 0;
	/// Import a subpart of the data from a QDataStream
	/// The array shape, strides and size are supposed to be valid when this function is called, and the data already allocated.
	/// You do not need to check boundaries.
	virtual QDataStream& istream(const VipNDArrayShape& start, const VipNDArrayShape& shape, QDataStream&) = 0;
	/// Export a block of data into a QTextStream with given separator between each pixel data.
	/// You do not need to check boundaries.
	virtual QTextStream& oTextStream(const VipNDArrayShape& start, const VipNDArrayShape& shape, QTextStream& stream, const QString& separator) const = 0;
};

class VipSharedHandle;

namespace detail
{
	VIP_DATA_TYPE_EXPORT const VipSharedHandle& _vip_internalNullHandle() noexcept;

	/// A null #VipNDArrayHandle, used for empty #VipNDArray.
	class NullHandle : public VipNDArrayHandle
	{
		friend VIP_DATA_TYPE_EXPORT VipNDArrayHandle* _vip_internalNullHandlePtr() noexcept;
		NullHandle() {}

	public:
		virtual NullHandle* copy() const { return (NullHandle*)vipNullHandlePtr(); }
		virtual void* dataPointer(const VipNDArrayShape&) const { return nullptr; }
		virtual int handleType() const { return Null; }
		virtual size_t hashValue() const { return 0; }
		virtual bool reshape(const VipNDArrayShape&) { return false; }
		virtual bool realloc(const VipNDArrayShape&) { return false; }
		virtual const char* dataName() const { return nullptr; }
		virtual qsizetype dataSize() const { return 1; }
		virtual int dataType() const { return 0; }
		virtual bool canExport(int) const { return false; }
		virtual bool canImport(int) const { return false; }
		virtual bool exportData(const VipNDArrayShape&, const VipNDArrayShape&, VipNDArrayHandle*, const VipNDArrayShape&, const VipNDArrayShape&) const { return false; }
		virtual bool importData(const VipNDArrayShape&, const VipNDArrayShape&, const VipNDArrayHandle*, const VipNDArrayShape&, const VipNDArrayShape&) { return false; }
		virtual bool fill(const VipNDArrayShape&, const VipNDArrayShape&, const QVariant&) { return false; }
		virtual QVariant toVariant(const VipNDArrayShape&) const { return QVariant(); }
		virtual void fromVariant(const VipNDArrayShape&, const QVariant&) {}
		virtual QDataStream& ostream(const VipNDArrayShape&, const VipNDArrayShape&, QDataStream& o) const { return o; }
		virtual QDataStream& istream(const VipNDArrayShape&, const VipNDArrayShape&, QDataStream& i) { return i; }
		virtual QTextStream& oTextStream(const VipNDArrayShape&, const VipNDArrayShape&, QTextStream& stream, const QString&) const { return stream; }
	};
}

/// A shared pointer class using Copy On Write, very close to QSharedDataPointer.
/// The managed type must provide the copy() member function.
class VipSharedHandle
{
	VipNDArrayHandle* d;

	static VIP_ALWAYS_INLINE VipNDArrayHandle* nullHandle() noexcept { return const_cast<VipNDArrayHandle*>(vipNullHandlePtr()); }
	static VIP_ALWAYS_INLINE bool isNull(const VipNDArrayHandle* h) noexcept { return h == vipNullHandlePtr(); }

public:
#if QT_VERSION < QT_VERSION_CHECK(5, 14, 0)
	VIP_ALWAYS_INLINE void detach()
	{
		if (d->ref.load() != 1)
			detach_helper();
	}
#else
	VIP_ALWAYS_INLINE void detach()
	{
		if (d->ref.loadRelaxed() != 1)
			detach_helper();
	}
#endif
	VIP_ALWAYS_INLINE VipNDArrayHandle& operator*()
	{
		detach();
		return *d;
	}
	VIP_ALWAYS_INLINE const VipNDArrayHandle& operator*() const noexcept { return *d; }
	VIP_ALWAYS_INLINE VipNDArrayHandle* operator->()
	{
		detach();
		return d;
	}
	VIP_ALWAYS_INLINE const VipNDArrayHandle* operator->() const noexcept { return d; }
	VIP_ALWAYS_INLINE VipNDArrayHandle* data()
	{
		detach();
		return d;
	}
	VIP_ALWAYS_INLINE const VipNDArrayHandle* data() const noexcept { return d; }
	VIP_ALWAYS_INLINE const VipNDArrayHandle* constData() const noexcept { return d; }
	VIP_ALWAYS_INLINE bool unique() const noexcept { return static_cast<int>(d->ref) == 1; }
	VIP_ALWAYS_INLINE bool isNull() const noexcept { return isNull(d); }
	VIP_ALWAYS_INLINE bool operator==(const VipSharedHandle& other) const noexcept { return d == other.d; }
	VIP_ALWAYS_INLINE bool operator!=(const VipSharedHandle& other) const noexcept { return d != other.d; }

	VIP_ALWAYS_INLINE VipSharedHandle() noexcept
	  : d(nullHandle())
	{
	}
	VIP_ALWAYS_INLINE ~VipSharedHandle() noexcept
	{
		if (!isNull(d) && !d->ref.deref())
			delete d;
	}

	VIP_ALWAYS_INLINE VipSharedHandle(VipNDArrayHandle* data) noexcept
	  : d(data ? data : nullHandle())
	{
		if (!isNull(d))
			d->ref.ref();
	}
	VIP_ALWAYS_INLINE VipSharedHandle(const VipSharedHandle& o) noexcept
	  : d(o.d)
	{
		if (!isNull(d))
			d->ref.ref();
	}
	VIP_ALWAYS_INLINE VipSharedHandle(VipSharedHandle&& o) noexcept
	  : d(o.d)
	{
		o.d = nullHandle();
	}
	VIP_ALWAYS_INLINE VipSharedHandle& operator=(const VipSharedHandle& o)
	{
		if (o.d != d) {
			if (!isNull(o.d))
				o.d->ref.ref();
			VipNDArrayHandle* old = d;
			d = o.d;
			if (!isNull(old) && !old->ref.deref())
				delete old;
		}
		return *this;
	}
	VIP_ALWAYS_INLINE VipSharedHandle& operator=(VipSharedHandle&& o) noexcept
	{
		std::swap(d, o.d);
		return *this;
	}

	VIP_ALWAYS_INLINE void swap(VipSharedHandle& other) noexcept { std::swap(d, other.d); }

private:
	VIP_ALWAYS_INLINE void detach_helper()
	{
		if (!isNull(d)) {
			VipNDArrayHandle* x = d->copy();
			x->ref.ref();
			if (!d->ref.deref())
				delete d;
			d = x;
		}
	}
};

/// Returns a NullHandle
inline const VipSharedHandle& vipNullHandle() noexcept
{
	static const VipSharedHandle& h = detail::_vip_internalNullHandle();
	return h;
}

namespace detail
{
	template<class Stream, class T, class = void>
	struct IsOstreamable : std::false_type
	{
	};
	template<class Stream, class T>
	struct IsOstreamable<Stream, T, std::void_t<decltype(std::declval<Stream&>() << std::declval<T&>())>> : std::true_type
	{
	};
	template<class Stream, class T, class = void>
	struct IsIstreamable : std::false_type
	{
	};
	template<class Stream, class T>
	struct IsIstreamable<Stream, T, std::void_t<decltype(std::declval<Stream&>() >> std::declval<T&>())>> : std::true_type
	{
	};

	// helper struct
	// special treatment for char type which is not handled properly by QDataStream
	template<class U>
	struct Ostream
	{
		QDataStream* stream;
		U operator()(const U& value) const
		{
			// Handle missing operators for char, long and unsigned long
			if constexpr (std::is_same_v<U, char>)
				(*stream) << (qint8)value;
			else if constexpr (std::is_same_v<U, long>)
				(*stream) << (qint32)value;
			else if constexpr (std::is_same_v<U, unsigned long>)
				(*stream) << (quint32)value;
			else
				(*stream) << value;
			return value;
		}
	};

	template<class U>
	struct Istream
	{
		QDataStream* stream;
		U operator()(const U&) const
		{
			if constexpr (std::is_same_v<U, char>) {
				qint8 tmp;
				(*stream) >> tmp;
				return tmp;
			}
			else if constexpr (std::is_same_v<U, long>) {
				qint32 tmp;
				(*stream) >> tmp;
				return (long)tmp;
			}
			else if constexpr (std::is_same_v<U, unsigned long>) {
				quint32 tmp;
				(*stream) >> tmp;
				return (unsigned long)tmp;
			}
			else {
				U tmp;
				(*stream) >> tmp;
				return tmp;
			}
		}
	};

	template<>
	struct Istream<long double>
	{
		QDataStream* stream;
		int LD_support;
		long double operator()(const long double&) const { return vipReadLELongDouble(LD_support, *stream); }
	};

	/// The standard #VipNDArrayHandle for dense array
	template<class T>
	struct StdHandle : public VipNDArrayHandle
	{
		bool own = true; // tells if the data pointer should be deleted

		void deleteInternal() noexcept
		{
			if (opaque && own) {
				if (deleter)
					deleter(opaque);
				else {
					if (!std::is_trivially_destructible_v<T>)
						std::destroy_n(static_cast<T*>(opaque), size);
					free(opaque);
				}
			}
			opaque = nullptr;
		}

		StdHandle() noexcept = default;

		StdHandle(const StdHandle& other)
		{
			if (other.size && other.opaque) {
				if ((opaque = malloc(other.size * sizeof(T)))) {
					// Construct
					if constexpr (!std::is_trivially_constructible_v<T> && !VipIsRgb_v<T> && !VipIsComplex_v<T>)
						std::uninitialized_value_construct_n(static_cast<T*>(opaque), other.size);
					// Copy
					if constexpr (std::is_trivial_v<T> || std::is_trivially_assignable_v<T, T> || VipIsRgb_v<T> || VipIsComplex_v<T>)
						memcpy(opaque, other.opaque, other.size * sizeof(T));
					else
						std::copy(static_cast<const T*>(other.opaque), static_cast<const T*>(other.opaque) + other.size, static_cast<T*>(opaque));

					shape = other.shape;
					strides = other.strides;
					size = other.size;
					// As soon as we access the image in non const way, consider that we have potentially non opaque pixels
					hasAlpha = true;
				}
			}
		}

		virtual StdHandle* copy() const { return new StdHandle(*this); }

		virtual void* dataPointer(const VipNDArrayShape& pos) const { return pos.isEmpty() ? (T*)opaque : (T*)opaque + vipFlatOffset<false>(strides, pos); }

		virtual ~StdHandle() { deleteInternal(); }

		virtual int handleType() const { return Standard; }

		virtual bool reshape(const VipNDArrayShape& new_shape)
		{
			shape = new_shape;
			size = vipComputeDefaultStrides<Vip::FirstMajor>(shape, strides);
			return true;
		}

		virtual bool realloc(const VipNDArrayShape& new_shape)
		{
			// Allocate before publishing: the shape, the strides and the size used
			// to be written first, so an allocation that failed left the handle
			// describing an array that does not exist, with a size and no buffer.
			VipNDArrayShape new_strides;
			const qsizetype new_size = vipComputeDefaultStrides<Vip::FirstMajor>(new_shape, new_strides);
			T* new_data = nullptr;
			if (new_size > 0) {
				new_data = (T*)malloc(new_size * sizeof(T));
				if (!new_data)
					return false;
				// Construct
				if constexpr (!std::is_trivially_constructible_v<T>)
					std::uninitialized_value_construct_n(new_data, new_size);
			}

			deleteInternal();
			shape = new_shape;
			strides = new_strides;
			size = new_size;
			opaque = new_data;
			own = true;
			hasAlpha = true;
			// remove deleter
			deleter = VipDeleteFunction();
			return true;
		}
		virtual void setOwnsData(bool o) { own = o; }
		virtual void* opaqueForPos(void* op, const VipNDArrayShape& pos) const { return static_cast<T*>(op) + vipFlatOffset<false>(strides, pos); }

		virtual const char* dataName() const { return vipTypeName(qMetaTypeId<T>()); }
		virtual qsizetype dataSize() const { return sizeof(T); }
		virtual int dataType() const { return qMetaTypeId<T>(); }
		virtual bool canExport(int data_type) const { return vipCanConvertStdTypes(qMetaTypeId<T>(), data_type) || vipCanConvert(qMetaTypeId<T>(), data_type); }
		virtual bool canImport(int data_type) const { return vipCanConvertStdTypes(data_type, qMetaTypeId<T>()) || vipCanConvert(data_type, qMetaTypeId<T>()); }

		virtual size_t hashValue() const
		{
			if (opaque)
				return vipHashBytes(opaque, size * sizeof(T));
			return 0;
		}

		virtual bool exportData(const VipNDArrayShape& this_start,
					const VipNDArrayShape& this_shape,
					VipNDArrayHandle* dst,
					const VipNDArrayShape& dst_start,
					const VipNDArrayShape& dst_shape) const
		{
			if (!dst->opaque || !opaque)
				return false;
			if (!vipCompareShapeSize(this_shape, dst_shape))
				return false;

			int this_type = qMetaTypeId<T>();
			int other_type = dst->dataType();
			if (other_type == this_type) {
				return vipArrayTransform(static_cast<const T*>(opaque) + vipFlatOffset<false>(strides, this_start),
							 this_shape,
							 strides,
							 static_cast<T*>(dst->opaque) + vipFlatOffset<false>(dst->strides, dst_start),
							 dst_shape,
							 dst->strides,
							 VipNullTransform());
			}

			if (vipCanConvertStdTypes(this_type, other_type)) // conversion of "standard" types (numeric, QString, QByteArray, complex)
				return convert(static_cast<const T*>(opaque) + vipFlatOffset<false>(strides, this_start),
					       this_type,
					       this_shape,
					       strides,
					       static_cast<quint8*>(dst->opaque) + vipFlatOffset<false>(dst->strides, dst_start) * dst->dataSize(),
					       other_type,
					       dst_shape,
					       dst->strides);
			else // any other conversion supported by the meta type system
				return vipArrayTransformVoid(static_cast<const T*>(opaque) + vipFlatOffset<false>(strides, this_start),
							     this_type,
							     this_shape,
							     strides,
							     static_cast<quint8*>(dst->opaque) + vipFlatOffset<false>(dst->strides, dst_start) * dst->dataSize(),
							     other_type,
							     dst_shape,
							     dst->strides);
		}

		virtual bool importData(const VipNDArrayShape& this_start,
					const VipNDArrayShape& this_shape,
					const VipNDArrayHandle* src,
					const VipNDArrayShape& src_start,
					const VipNDArrayShape& src_shape)
		{
			if (!src->opaque || !opaque)
				return false;
			if (!vipCompareShapeSize(this_shape, src_shape))
				return false;

			int this_type = qMetaTypeId<T>();
			int other_type = src->dataType();
			if (other_type == this_type) {
				return vipArrayTransform(static_cast<const T*>(src->opaque) + vipFlatOffset<false>(src->strides, src_start),
							 src_shape,
							 src->strides,
							 static_cast<T*>(opaque) + vipFlatOffset<false>(strides, this_start),
							 this_shape,
							 strides,
							 VipNullTransform());
			}

			if (vipCanConvertStdTypes(other_type, this_type)) // conversion of "standard" types (numeric, QString, QByteArray, complex)
				return convert(static_cast<const quint8*>(src->opaque) + vipFlatOffset<false>(src->strides, src_start) * src->dataSize(),
					       other_type,
					       src_shape,
					       src->strides,
					       static_cast<T*>(opaque) + vipFlatOffset<false>(strides, this_start),
					       this_type,
					       this_shape,
					       strides);
			else
				return vipArrayTransformVoid(static_cast<const quint8*>(src->opaque) + vipFlatOffset<false>(src->strides, src_start) * src->dataSize(),
							     other_type,
							     src_shape,
							     src->strides,
							     static_cast<T*>(opaque) + vipFlatOffset<false>(strides, this_start),
							     this_type,
							     this_shape,
							     strides);
		}

		virtual bool fill(const VipNDArrayShape& _start, const VipNDArrayShape& _shape, const QVariant& value)
		{
			if (!value.canConvert(VIP_META(qMetaTypeId<T>())))
				return false;

			vipInplaceArrayTransform(static_cast<T*>(opaque) + vipFlatOffset<false>(strides, _start), _shape, strides, VipFillTransform<T>(value.value<T>()));
			return true;
		}

		T* ptr(const VipNDArrayShape& sh) { return ((T*)opaque) + vipFlatOffset<false>(strides, sh); }

		virtual QVariant toVariant(const VipNDArrayShape& sh) const { return QVariant::fromValue(*const_cast<StdHandle*>(this)->ptr(sh)); }

		virtual void fromVariant(const VipNDArrayShape& sh, const QVariant& val) { this->ptr(sh)[0] = val.value<T>(); }

		virtual QDataStream& ostream(const VipNDArrayShape& _start, const VipNDArrayShape& _shape, QDataStream& o) const
		{
			if constexpr (IsOstreamable<QDataStream, T>::value) {

				Ostream<T> out;
				out.stream = &o;
				// be carefull of the storage of float/double data type
				if VIP_CONSTEXPR (std::is_same<double, T>::value || std::is_same<complex_d, T>::value)
					o.setFloatingPointPrecision(QDataStream::DoublePrecision);
				else
					o.setFloatingPointPrecision(QDataStream::SinglePrecision);
				// One thread: this functor writes each element into a single stream,
				// and the transform is parallel as soon as the iteration thread count
				// is raised. Several threads would race on the stream and, even
				// without corrupting it, would write the elements out of order, which
				// the reader has no way of noticing.
				vipInplaceArrayTransform(static_cast<T*>(opaque) + vipFlatOffset<false>(strides, _start), _shape, strides, out, 1);
			}
			return o;
		}

		virtual QDataStream& istream(const VipNDArrayShape& _start, const VipNDArrayShape& _shape, QDataStream& i)
		{
			if constexpr (IsIstreamable<QDataStream, T>::value) {
				if constexpr (std::is_same<long double, T>::value) {
					// long double is a special case
					Istream<long double> in;
					in.stream = &i;
					in.LD_support = i.device()->property("_vip_LD").toUInt();
					i.setFloatingPointPrecision(QDataStream::DoublePrecision);
					// One thread, as for writing: the elements come out of the stream
					// in one order and must be stored in that order.
					vipInplaceArrayTransform(static_cast<long double*>(opaque) + vipFlatOffset<false>(strides, _start), _shape, strides, in, 1);
				}
				else {
					Istream<T> in;
					in.stream = &i;
					// be carefull of the storage of float/double data type
					if VIP_CONSTEXPR (std::is_same<double, T>::value || std::is_same<complex_d, T>::value)
						i.setFloatingPointPrecision(QDataStream::DoublePrecision);
					else
						i.setFloatingPointPrecision(QDataStream::SinglePrecision);
					vipInplaceArrayTransform(static_cast<T*>(opaque) + vipFlatOffset<false>(strides, _start), _shape, strides, in, 1);
				}
			}
			return i;
		}

		virtual QTextStream& oTextStream(const VipNDArrayShape& _start, const VipNDArrayShape& _shape, QTextStream& stream, const QString& separator) const
		{
			static_assert(!std::is_same_v<T, NullType>);
			if constexpr (IsOstreamable<QTextStream, T>::value) {
				struct Otextstream
				{
					QTextStream* stream;
					QString sep;
					T operator()(const T& value) const
					{
						(*stream) << value << sep;
						return value;
					}
				};
				Otextstream ou;
				ou.stream = &stream;
				ou.sep = separator;
				vipInplaceArrayTransform(static_cast<T*>(opaque) + vipFlatOffset<false>(strides, _start), _shape, strides, ou, 1);
			}
			return stream;
		}
	};

	VIP_DATA_TYPE_EXPORT VipSharedHandle getHandle(int handle_type, int metatype);

	VIP_DATA_TYPE_EXPORT bool hasStandardArrayType(int metatype);
}

/// Register a new #VipSharedHandle class for given type, or a NullHandle if the type was not registered.
VIP_DATA_TYPE_EXPORT int vipRegisterArrayType(int handleType, int metaType, const VipSharedHandle& handle);

/// Returns a VipSharedHandle object already allocated for given type, or a NullHandle if the type was not registered.
VIP_DATA_TYPE_EXPORT VipSharedHandle vipCreateArrayHandle(int handleType, int metaType, const VipNDArrayShape& shape);

/// Returns a VipSharedHandle for given type with the fields \a opaque, \a shape, \a size and \ strides already set, or a NullHandle if the type was not registered.
VIP_DATA_TYPE_EXPORT VipSharedHandle vipCreateArrayHandle(int handleType, int metaType, void* ptr, const VipNDArrayShape& shape, const VipDeleteFunction& del);

/// Returns a VipSharedHandle for given type, or a NullHandle if the type was not registered.
VIP_DATA_TYPE_EXPORT VipSharedHandle vipCreateArrayHandle(int handleType, int metaType);

template<class T>
inline void vipRegisterStandardArrayHandle()
{
	static std::atomic<bool> init{ false };
	if (!init.exchange(true) && !detail::hasStandardArrayType(qMetaTypeId<T>()))
		vipRegisterArrayType(VipNDArrayHandle::Standard, qMetaTypeId<T>(), VipSharedHandle(new detail::StdHandle<T>()));
}

/// Returns a VipSharedHandle for given type.Register it if it has not been registered yet.
template<class T>
VipSharedHandle vipCreateArrayHandle()
{
	VipSharedHandle handle = vipCreateArrayHandle(VipNDArrayHandle::Standard, qMetaTypeId<T>());
	if (handle == vipNullHandle()) {
		vipRegisterStandardArrayHandle<T>();
		handle = vipCreateArrayHandle(VipNDArrayHandle::Standard, qMetaTypeId<T>());
	}
	return handle;
}

/// Returns an already allocated VipSharedHandle for given type. Register it if it has not been registered yet.
template<class T>
VipSharedHandle vipCreateArrayHandle(const VipNDArrayShape& shape)
{
	VipSharedHandle handle = vipCreateArrayHandle(VipNDArrayHandle::Standard, qMetaTypeId<T>(), shape);
	if (handle == vipNullHandle()) {
		vipRegisterStandardArrayHandle<T>();
		handle = vipCreateArrayHandle(VipNDArrayHandle::Standard, qMetaTypeId<T>(), shape);
	}
	return handle;
}

/// Returns a VipSharedHandle for given type with the fields \a opaque, \a shape, \a size already set. Register it if it has not been registered yet.
template<class T>
VipSharedHandle vipCreateArrayHandle(T* ptr, const VipNDArrayShape& shape, const VipDeleteFunction& del)
{
	VipSharedHandle handle = ::vipCreateArrayHandle(VipNDArrayHandle::Standard, qMetaTypeId<T>(), (void*)ptr, shape, del);
	if (handle == vipNullHandle()) {
		vipRegisterStandardArrayHandle<T>();
		handle = vipCreateArrayHandle(VipNDArrayHandle::Standard, qMetaTypeId<T>(), (void*)ptr, shape, del);
	}
	return handle;
}

namespace detail
{
	/// A VipNDArrayHandle that provides a view on another VipNDArrayHandle
	struct ViewHandle : public VipNDArrayHandle
	{
		const VipSharedHandle handle;
		VipNDArrayShape start;
		bool pointerView = false; // tells if this handle is a pointer view (work on data that do not belong to another VipNDArray)
		void* ptr = nullptr;	  // pointer to the actual data start for the view

		ViewHandle() noexcept = default;
		ViewHandle(const ViewHandle& other)
		  : handle(other.handle)
		  , start(other.start)
		  , pointerView(other.pointerView)
		  , ptr(other.ptr)
		{
			opaque = other.opaque;
			strides = other.strides;
			size = other.size;
			shape = other.shape;
			hasAlpha = other.hasAlpha;
		}
		ViewHandle(const ViewHandle& other, const VipNDArrayShape& st, const VipNDArrayShape& sh)
		  : handle(other.handle)
		  , pointerView(other.pointerView)
		{
			start = other.start + st;
			opaque = other.opaque;
			ptr = other.opaqueForPos(other.handle->opaque, start);
			strides = other.strides;
			size = vipShapeToSize(sh);
			shape = sh;
			hasAlpha = other.hasAlpha;
		}
		ViewHandle(const VipSharedHandle& other, const VipNDArrayShape& start, const VipNDArrayShape& sh)
		  : handle(other)
		  , start(start)
		  , pointerView(false)
		{
			shape = sh;
			ptr = other->opaqueForPos(other->opaque, start);
			opaque = other->opaque;
			strides = other->strides;
			size = vipShapeToSize(sh);
			hasAlpha = other->hasAlpha;
		}
		ViewHandle(void* ptr, int type, const VipNDArrayShape& sh, const VipNDArrayShape& _strides)
		  : handle(vipCreateArrayHandle(Standard, type, ptr, sh, VipDeleteFunction()))
		  , pointerView(true)
		{
			// Said once, at construction: the destructor used to clear the buffer of
			// the shared handle instead, which pulled it from under every other view
			// built on the same one.
			const_cast<VipNDArrayHandle*>(handle.data())->setOwnsData(false);
			opaque = this->ptr = handle->opaque;
			strides = _strides;
			size = handle->size;
			shape = handle->shape;
			start = VipNDArrayShape(sh.size(), 0);
			hasAlpha = true;
			if (strides.isEmpty())
				strides = handle->strides;
			else
				const_cast<VipNDArrayHandle*>(handle.data())->strides = strides;
		}

		~ViewHandle() {}
		virtual ViewHandle* copy() const { return new ViewHandle(*this); }
		virtual void* dataPointer(const VipNDArrayShape& pos) const { return handle->dataPointer(pos + start); }
		virtual bool reshape(const VipNDArrayShape&) { return false; }
		virtual bool realloc(const VipNDArrayShape&) { return false; }
		virtual int handleType() const { return View; }
		virtual void* opaqueForPos(void* op, const VipNDArrayShape& pos) const { return handle->opaqueForPos(op, pos); }

		virtual const char* dataName() const { return handle->dataName(); }
		virtual qsizetype dataSize() const { return handle->dataSize(); }
		virtual int dataType() const { return handle->dataType(); }
		virtual bool canExport(int type) const { return handle->canExport(type); }
		virtual bool canImport(int type) const { return handle->canImport(type); }
		virtual bool exportData(const VipNDArrayShape& this_start,
					const VipNDArrayShape& this_shape,
					VipNDArrayHandle* dst,
					const VipNDArrayShape& dst_start,
					const VipNDArrayShape& dst_shape) const
		{
			return handle->exportData(this_start + start, this_shape, dst, dst_start, dst_shape);
		}
		virtual bool importData(const VipNDArrayShape& this_start,
					const VipNDArrayShape& this_shape,
					const VipNDArrayHandle* src,
					const VipNDArrayShape& src_start,
					const VipNDArrayShape& src_shape)
		{
			return const_cast<VipNDArrayHandle*>(handle.data())->importData(this_start + start, this_shape, src, src_start, src_shape);
		}

		virtual bool fill(const VipNDArrayShape& _start, const VipNDArrayShape& _shape, const QVariant& value)
		{
			return const_cast<VipNDArrayHandle*>(handle.data())->fill(_start + this->start, _shape, value);
		}
		virtual QVariant toVariant(const VipNDArrayShape& pos) const { return handle->toVariant(pos + start); }
		virtual void fromVariant(const VipNDArrayShape& pos, const QVariant& v) { return const_cast<VipNDArrayHandle*>(handle.data())->fromVariant(pos + start, v); }
		virtual QDataStream& ostream(const VipNDArrayShape& _start, const VipNDArrayShape& _shape, QDataStream& o) const { return handle->ostream(this->start + _start, _shape, o); }
		virtual QDataStream& istream(const VipNDArrayShape& _start, const VipNDArrayShape& _shape, QDataStream& i)
		{
			return const_cast<VipNDArrayHandle*>(handle.data())->istream(_start + this->start, _shape, i);
		}
		virtual QTextStream& oTextStream(const VipNDArrayShape& _start, const VipNDArrayShape& _shape, QTextStream& stream, const QString& sep) const
		{
			return handle->oTextStream(this->start + _start, _shape, stream, sep);
		}
		virtual size_t hashValue() const;
	};

}

#endif
