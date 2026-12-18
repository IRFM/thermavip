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

#include <iostream>
#include <cmath>
#include <set>
#include <atomic>
#include <deque>

#define NPY_NO_DEPRECATED_API NPY_1_7_API_VERSION

// Except with msvc, unused-function warning on _import_array() (?)
#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wunused-function"
// #pragma GCC diagnostic pop
#elif defined __clang__
#pragma clang diagnostic ignored "-Wunused-function"
// #pragma clang diagnostic pop
#endif

// undef _DEBUG or pyconfig.h will automatically try to link to python34_d.lib
#undef _DEBUG
extern "C" {

#include "Python.h"
#include "frameobject.h"
#include "numpy/arrayobject.h"
#include <frameobject.h>
#include <traceback.h>

#if !defined(_WIN32) && (defined(__unix__) || defined(__unix) || (defined(__APPLE__) && defined(__MACH__)))
#include <dlfcn.h>
#endif
}

#include <iostream>

#include <QCoreApplication>
#include <QFileInfo>
#include <QDir>
#include <QMutex>
#include <QWaitCondition>
#include <QDateTime>
#include <QThread>
#include <QProcess>
#include <QReadWriteLock>
#include <QLibrary>

#include "VipDataType.h"
#include "VipLogging.h"
#include "VipPyOperation.h"
#include "VipEnvironment.h"
#include "VipProcessingObject.h"
#include "VipCore.h"
#include "VipSleep.h"

#define PY_BUILD_VERSION(major, minor, micro) ((major << 24) | (minor << 16) | (micro << 8) | (0 << 4) | (0 << 0))

quint64 vipPyThreadId()
{
	return (quint64)QThread::currentThreadId();
}

#if PY_MINOR_VERSION < 4
/// @brief Reinplementation of PyGILState_Check for older Python version
static inline int PyGILState_Check(void)
{
	PyThreadState* tstate = (PyThreadState*)_PyThreadState_Current._value;
	return tstate && (tstate == PyGILState_GetThisThreadState());
}
#endif

#include "VipPyProcessing.h"

QString vipGetPythonDirectory()
{
	QString path = vipGetDataDirectory() + "Python/";
	QDir dir(path);
	if (!dir.exists())
		dir.mkdir(path);

	return path;
}

QString vipGetPythonScriptsDirectory()
{
	QString path = vipGetPythonDirectory() + "Scripts/";
	QDir dir(path);
	if (!dir.exists())
		dir.mkdir(path);

	return path;
}

static VipPyObject importPyQtOrPySide()
{
	static VipPyObject qt;
	if (!qt) {

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
		qt = VipPyObject(PyImport_ImportModule("PySide2"), borrow_t{});
		if (!qt) {
			VipPyError::clear();
			qt = VipPyObject(PyImport_ImportModule("PyQt5"), borrow_t{});
		}
#else
		qt = VipPyObject(PyImport_ImportModule("PySide6"), borrow_t{});
		if (!qt) {
			VipPyError::clear();
			qt = VipPyObject(PyImport_ImportModule("PyQt6"), borrow_t{});
		}
#endif
	}
	return qt;
}

static VipPyObject& importThermavip()
{
	static VipPyObject thermavip = VipPyObject(PyImport_ImportModule("Thermavip"), borrow_t{});
	return thermavip;
}

static VipPyObject& importProcessing()
{
	importThermavip();
	static VipPyObject processing = VipPyObject(PyImport_ImportModule("Thermavip.Processing"), borrow_t{});
	return processing;
}

static VipPyObject& importIODevice()
{
	importThermavip();
	static VipPyObject iodevice = VipPyObject(PyImport_ImportModule("Thermavip.IODevice"), borrow_t{});
	return iodevice;
}

static VipPyObject& importShape()
{
	importThermavip();
	static VipPyObject shape = VipPyObject(PyImport_ImportModule("Thermavip.Shape"), borrow_t{});
	return shape;
}

static VipPyObject& importQtCpp()
{
	importThermavip();
	static VipPyObject cpp = VipPyObject(PyImport_ImportModule("Thermavip.QtCpp"), borrow_t{});
	return cpp;
}

static VipPyObject& pyAnyDataType()
{
	static VipPyObject any_data_type = importThermavip().getMember("VipAnyData");
	return any_data_type;
}

static VipPyObject& pyPointVectorType()
{
	static VipPyObject inst = importThermavip().getMember("VipPointVector");
	return inst;
}

static VipPyObject& pyIntervalSampleVectorType()
{
	static VipPyObject inst = importThermavip().getMember("VipIntervalSampleVector");
	return inst;
}

static VipPyObject& pyShapeType()
{
	static VipPyObject inst = importShape().getMember("VipShape");
	return inst;
}

static VipPyObject& pySceneModelType()
{
	static VipPyObject inst = importShape().getMember("VipSceneModel");
	return inst;
}

VipAnyData vipAnyDataFromPython(const VipPyObject& obj, VipProcessingObject* source)
{
	VipAnyData ret;
	if (source) {
		ret.setSource(source);
		ret.setAttributes(source->attributes());
	}
	ret.setData(obj.getMember("data").toVariant());
	ret.setTime(obj.getMember("time").toVariant().toLongLong());

	const auto attrs = obj.getMember("attributes").toVariant().value<QVariantMap>();
	for (auto it = attrs.begin(); it != attrs.end(); ++it) {
		vip_debug("%s %s\n", it.key().toLatin1().data(), it.value().toString().toLatin1().data());
	}

	ret.setAttributes(attrs);
	return ret;
}

void* vipAnyDataToPython(const VipAnyData& any)
{
	QVariantMap kwargs;
	kwargs.insert("data", any.data());
	kwargs.insert("time", any.time());
	const auto attrs = any.attributes();
	for (auto it = attrs.begin(); it != attrs.end(); ++it)
		kwargs.insert(it.key(), it.value());

	return pyAnyDataType().callMember("__call__", QVariantList(), kwargs).release();
}

VipShape vipShapeFromPython(const VipPyObject& obj)
{
	VipShape ret;
	const VipNDArrayType<double> points = obj.getMember("points").toVariant().value<VipNDArray>().toDouble();
	if (!points.isEmpty() && points.shapeCount() == 2 && points.shape(1) == 2) {
		if (points.shape(0) == 1)
			ret.setPoint(QPointF(points[0], points[1]));
		else {
			QPolygonF poly;
			for (qsizetype i = 0; i < points.shape(0); ++i)
				poly.push_back({ points(i, 0), points(i, 1) });
			if (poly.front() == poly.back())
				ret.setPolygon(poly);
			else
				ret.setPolyline(poly);
		}
	}
	ret.setAttributes(obj.getMember("attributes").toVariant().value<QVariantMap>());
	ret.setGroup(obj.getMember("group").toVariant().toString());
	return ret;
}

void* vipShapeToPython(const VipShape& any)
{
	QPolygonF poly;
	if (any.type() == VipShape::Point)
		poly.push_back(any.point());
	else if (any.type() == VipShape::Polyline)
		poly = any.polyline();
	else
		poly = any.polygon();

	QVariant points;
	if (!any.isNull()) {
		VipNDArrayType<double> ar(vipVector(poly.size(), 2));
		memcpy(ar.data(), poly.data(), poly.size() * sizeof(QPointF));
		points = vipToVariant(VipNDArray(ar));
	}
	QVariantList args;
	args << points << vipToVariant(any.attributes()) << any.group();
	return pyShapeType().callMember("__call__", args).release();
}

VipSceneModel vipSceneModelFromPython(const VipPyObject& _obj)
{
	VipPyObject& obj = const_cast<VipPyObject&>(_obj);
	VipSceneModel ret;
	QVariantList groups = obj.getMember("groups").toVariant().value<QVariantList>();
	for (const auto& gr : groups) {
		auto group = gr.toString();
		auto shapes = obj.callMember("shapes_for_group", QVariantList() << gr);
		for (qsizetype i = 0; i < shapes.length(); ++i) {
			auto shape = vipShapeFromPython(shapes.at(i));
			ret.add(group, shape);
		}
	}
	ret.setAttributes(obj.getMember("attributes").toVariant().value<QVariantMap>());
	return ret;
}

void* vipSceneModelToPython(const VipSceneModel& any)
{
	auto ret = pySceneModelType().callMember("__call__");
	const QStringList groups = any.groups();
	for (const auto& gr : groups) {
		const auto gr_shapes = any.shapes(gr);
		for (const auto& shape : gr_shapes) {
			VipPyObject sh(vipShapeToPython(shape), borrow_t{});
			ret.callMember("add_shape", QVariantList() << vipToVariant(VipPyObjectPtr(new VipPyObject(sh))));
		}
	}
	ret.setMember("attributes", VipPyObject(vipVariantToPython(vipToVariant(any.attributes())), borrow_t{}));
	return ret.release();
}

static VipPointVector vipPointVectorFromPython(const VipPyObject& obj)
{
	VipPointVector ret;
	const auto x = obj.getMember("x").toVariant().value<VipNDArray>();
	const auto y = obj.getMember("y").toVariant().value<VipNDArray>();
	return vipCreatePointVector(x, y);
}

static void* vipPointVectorToPython(const VipPointVector& obj)
{
	VipNDArrayType<double> x(vipVector(obj.size()));
	VipNDArrayType<double> y(vipVector(obj.size()));
	double* _x = x.data();
	double* _y = y.data();
	for (qsizetype i = 0; i < obj.size(); ++i) {
		_x[i] = obj[i].x();
		_y[i] = obj[i].y();
	}
	auto* ret = pyPointVectorType().callMember("__call__", QVariantList() << vipToVariant(VipNDArray(x)) << vipToVariant(VipNDArray(y))).release();
	if (!ret) {
		vip_debug("%s\n", VipPyError(compute_error_t{}).toString().toLatin1().data());
	}
	return ret;
}

static VipIntervalSampleVector vipIntervalSampleVectorFromPython(const VipPyObject& obj)
{
	const VipNDArrayType<double> intervals = obj.getMember("intervals").toVariant().value<VipNDArray>().toDouble();
	const VipNDArrayType<double> values = obj.getMember("values").toVariant().value<VipNDArray>().toDouble();
	if (intervals.shapeCount() != 2 || values.shapeCount() != 1 || intervals.shape(0) != values.shape(0))
		return {};

	VipIntervalSampleVector ret;
	for (qsizetype i = 0; i < values.size(); ++i) {
		ret.push_back(VipIntervalSample(values[i], VipInterval(intervals(i, 0), intervals(i, 1))));
	}
	return ret;
}

static QStringList listPyDir(const QString& dir)
{
	QDir d(dir);
	QFileInfoList lst = d.entryInfoList(QStringList(), QDir::NoDotAndDotDot | QDir::Files | QDir::Dirs, QDir::Name);
	QStringList res;
	for (int i = 0; i < lst.size(); ++i) {
		if (lst[i].isDir())
			res += listPyDir(lst[i].canonicalFilePath());
		else if (lst[i].suffix() == "py")
			res += lst[i].canonicalFilePath();
	}
	return res;
}

// tells if PyFinalize() has been called
static bool __python_closed = false;

// Numpy to Qt metatype id
int vipNumpyToQt(int type)
{
	switch (type) {
		case NPY_BOOL:
			return QMetaType::Bool;
		case NPY_BYTE:
			return QMetaType::Char;
		case NPY_UBYTE:
			return QMetaType::UChar;
		case NPY_SHORT:
			return QMetaType::Short;
		case NPY_USHORT:
			return QMetaType::UShort;
		case NPY_INT:
			return QMetaType::Int;
		case NPY_UINT:
			return QMetaType::UInt;
		case NPY_LONG:
			return QMetaType::Long;
		case NPY_ULONG:
			return QMetaType::ULong;
		case NPY_LONGLONG:
			return QMetaType::LongLong;
		case NPY_ULONGLONG:
			return QMetaType::ULongLong;
		case NPY_FLOAT:
			return QMetaType::Float;
		case NPY_DOUBLE:
			return QMetaType::Double;
		case NPY_CFLOAT:
			return qMetaTypeId<complex_f>();
		case NPY_CDOUBLE:
			return qMetaTypeId<complex_d>();
		case NPY_LONGDOUBLE:
			return qMetaTypeId<vip_long_double>();
	}
	return 0;
}

// Qt to numpy metatype id
int vipQtToNumpy(int type)
{
	switch (type) {
		case QMetaType::Bool:
			return NPY_BOOL;
		case QMetaType::Char:
			return NPY_BYTE;
		case QMetaType::UChar:
			return NPY_UBYTE;
		case QMetaType::Short:
			return NPY_SHORT;
		case QMetaType::UShort:
			return NPY_USHORT;
		case QMetaType::Int:
			return NPY_INT;
		case QMetaType::UInt:
			return NPY_UINT;
		case QMetaType::Long:
			return NPY_LONG;
		case QMetaType::ULong:
			return NPY_ULONG;
		case QMetaType::LongLong:
			return NPY_LONGLONG;
		case QMetaType::ULongLong:
			return NPY_ULONGLONG;
		case QMetaType::Float:
			return NPY_FLOAT;
		case QMetaType::Double:
			return NPY_DOUBLE;
	}

	if (type == qMetaTypeId<complex_f>())
		return NPY_CFLOAT;
	else if (type == qMetaTypeId<complex_d>())
		return NPY_CDOUBLE;
	else if (type == qMetaTypeId<vip_long_double>())
		return NPY_LONGDOUBLE;

	return -1;
}

// Vector of Python to QVariant converters
static QVector<python_to_variant>& getToVariant()
{
	static QVector<python_to_variant> instance;
	return instance;
}

// Vector of QVariant to Python converters
static QVector<variant_to_python>& getToPython()
{
	static QVector<variant_to_python> instance;
	return instance;
}

void vipRegisterToVariantConverter(python_to_variant fun)
{
	getToVariant().push_back(fun);
}

void vipRegisterToPythonConverter(variant_to_python fun)
{
	getToPython().push_back(fun);
}

static bool& doesAllowVipPyObject()
{
	thread_local bool allow = false;
	return allow;
}

struct AllowVipPyObject
{
	static int& recursCount() noexcept
	{
		thread_local int recurs = 0;
		return recurs;
	}
	AllowVipPyObject(bool allow) noexcept
	{
		if (++recursCount() == 1)
			doesAllowVipPyObject() = allow;
	}
	~AllowVipPyObject() noexcept
	{
		if (--recursCount() == 0)
			doesAllowVipPyObject() = false;
	}
};

QVariant vipPythonToVariant(const void* pyobject, bool allowVipPyObject)
{
	try {

		AllowVipPyObject allow(allowVipPyObject);

		if (!pyobject || pyobject == Py_None)
			return QVariant();

		// Handle pure Python wrappers
		if (Py_IS_TYPE((PyObject*)pyobject, (PyTypeObject*)pyAnyDataType().pyObject()))
			return vipToVariant(vipAnyDataFromPython(VipPyObject((void*)pyobject)));

		if (Py_IS_TYPE((PyObject*)pyobject, (PyTypeObject*)pyPointVectorType().pyObject()))
			return vipToVariant(vipPointVectorFromPython(VipPyObject((void*)pyobject)));

		if (Py_IS_TYPE((PyObject*)pyobject, (PyTypeObject*)pyIntervalSampleVectorType().pyObject()))
			return vipToVariant(vipIntervalSampleVectorFromPython(VipPyObject((void*)pyobject)));

		if (Py_IS_TYPE((PyObject*)pyobject, (PyTypeObject*)pyShapeType().pyObject()))
			return vipToVariant(vipShapeFromPython(VipPyObject((void*)pyobject)));

		if (Py_IS_TYPE((PyObject*)pyobject, (PyTypeObject*)pySceneModelType().pyObject()))
			return vipToVariant(vipSceneModelFromPython(VipPyObject((void*)pyobject)));

		// Handle other types (ndarray, list, dict, ...)
		for (int i = 0; i < getToVariant().size(); ++i) {
			QVariant tmp = getToVariant()[i]((PyObject*)pyobject);
			if (!tmp.isNull())
				return tmp;
		}

		if (allowVipPyObject)
			return QVariant::fromValue(VipPyObjectPtr(new VipPyObject((void*)pyobject)));
	}
	catch (const std::exception& e) {
		return QVariant::fromValue(VipErrorData(e.what()));
	}
	catch (...) {
		return QVariant::fromValue(VipErrorData("unknown error"));
	}
	return QVariant();
}

void* vipVariantToPython(const QVariant& variant)
{
	try {

		if (variant.userType() == 0) {
			Py_RETURN_NONE;
		}

		if (variant.userType() == qMetaTypeId<VipPyObjectPtr>()) {
			VipPyObjectPtr ptr = variant.value<VipPyObjectPtr>();
			if (!ptr) {
				Py_RETURN_NONE;
			}
			PyObject* obj = (PyObject*)ptr->pyObject();
			if (!obj)
				Py_RETURN_NONE;
			Py_INCREF(obj);
			return obj;
		}

		if (variant.userType() == qMetaTypeId<VipAnyData>())
			return vipAnyDataToPython(variant.value<VipAnyData>());

		if (variant.userType() == qMetaTypeId<VipShape>())
			return vipShapeToPython(variant.value<VipShape>());

		if (variant.userType() == qMetaTypeId<VipSceneModel>())
			return vipSceneModelToPython(variant.value<VipSceneModel>());

#ifdef VIP_WITH_VTK
		if (variant.userType() == qMetaTypeId<VipVTKObject>())
			return vipPythonFromVTK(variant.value<VipVTKObject>().data()).release();
#endif

		if (QObject* obj = variant.value<QObject*>()) {
			auto pyobj = vipPythonFromQObject(obj);
			if (pyobj)
				return pyobj.release();
		}
		else {

			for (int i = 0; i < getToPython().size(); ++i) {
				void* tmp = getToPython()[i](variant);
				if (tmp)
					return tmp;
			}
		}
	}
	catch (...) {
	}
	Py_RETURN_NONE;
}

#ifdef VIP_WITH_VTK
#include "vtkObject.h"
#include "VipVTKObject.h"
struct PyVTKObject
{
	PyObject_HEAD PyObject* vtk_dict; // each object has its own dict
	PyObject* vtk_weakreflist;	  // list of weak references via python
	void* vtk_class;		  // information about the class
	vtkObjectBase* vtk_ptr;		  // pointer to the C++ object
	Py_ssize_t* vtk_buffer;		  // ndims, shape, strides for Py_buffer
	unsigned long* vtk_observers;	  // used to find our observers
	unsigned int vtk_flags;		  // flags (see list above)
};
#endif

static QVariant stdToVariant(void* pyobject)
{
	QVariant res;
	PyObject* res_object = (PyObject*)pyobject;

	if (PyByteArray_Check(res_object)) {
		int size = PyByteArray_Size(res_object);
		char* data = PyByteArray_AsString(res_object);
		res = QVariant(QByteArray(data, size));
	}
	else if (PyBytes_Check(res_object)) {
		int size = PyBytes_Size(res_object);
		char* data = PyBytes_AsString(res_object);
		res = QVariant(QByteArray(data, size));
	}
	else if (PyUnicode_Check(res_object)) {
		Py_ssize_t size = 0;
		wchar_t* data = PyUnicode_AsWideCharString(res_object, &size);
		res = QVariant(QString::fromWCharArray(data, size));
		PyMem_Free(data);
	}
	else if (PyLong_Check(res_object)) {
		res = QVariant(PyLong_AsLongLong(res_object));
	}
	else if (PyBool_Check(res_object)) {
		res = QVariant(res_object == Py_True);
	}
	else if (PyFloat_Check(res_object)) {
		res = QVariant(PyFloat_AsDouble(res_object));
	}
	else if (PyArray_Check(res_object)) {
		// Py_INCREF(res_object);
		// VipNDArray ar = PyNDArray(res_object).copy();
		VipNDArray ar = vipFromNumpyArray(res_object);
		if (ar.shapeCount() == 3 && ar.shape(2) == 3) {
			// RGB image
			QImage img(ar.shape(1), ar.shape(0), QImage::Format_ARGB32);
			uint* bits = (uint*)img.bits();

			if (ar.dataType() != QMetaType::UChar) {
				VipNDArrayType<double> ard = ar.toDouble();
				vipEval(ard, vipClamp(ard, 0., 255.));
				ar = vipCast<uchar>(ard);
			}

			const uchar* pix = (const uchar*)ar.constData();
			int size = img.width() * img.height();
			for (int i = 0; i < size; ++i, pix += 3) {
				bits[i] = qRgb(pix[0], pix[1], pix[2]);
			}
			ar = vipToArray(img);
		}
		res = QVariant::fromValue(ar);
	}
	else if (PyComplex_Check(res_object)) {
		Py_complex comp = PyComplex_AsCComplex(res_object);
		res = QVariant::fromValue(complex_d(comp.real, comp.imag));
	}
	else if (PyList_Check(res_object)) {
		int len = PyList_GET_SIZE(res_object);
		QVariantList tmp;
		for (int i = 0; i < len; ++i) {
			PyObject* obj = PyList_GetItem(res_object, i);
			tmp.append(vipPythonToVariant(obj, doesAllowVipPyObject()));
		}
		res = QVariant::fromValue(tmp);
	}
	else if (PyTuple_Check(res_object)) {
		int len = PyTuple_GET_SIZE(res_object);
		QVariantList tmp;
		for (int i = 0; i < len; ++i) {
			PyObject* obj = PyTuple_GetItem(res_object, i);
			tmp.append(vipPythonToVariant(obj, doesAllowVipPyObject()));
		}
		res = QVariant::fromValue(tmp);
	}
	else if (PyDict_Check(res_object)) {
		PyObject *key, *value;
		Py_ssize_t pos = 0;
		QVariantMap tmp;

		while (PyDict_Next(res_object, &pos, &key, &value)) {
			/* do something interesting with the values... */
			if (key && value) {
				QString k = vipPythonToVariant(key, doesAllowVipPyObject()).toString();
				QVariant v = vipPythonToVariant(value, doesAllowVipPyObject());
				tmp[k] = v;
			}
		}
		res = QVariant::fromValue(tmp);
	}
	else if (PyArray_IsIntegerScalar(res_object)) // strcmp(res_object->ob_type->tp_name,"numpy.int64")==0)
	{
		long long value = PyLong_AsLongLong(res_object);
		res = QVariant(value);
	}
	else if (PyArray_IsAnyScalar(res_object)) // strcmp(res_object->ob_type->tp_name,"numpy.int64")==0)
	{
		vip_double value = PyFloat_AsDouble(res_object);
		res = QVariant::fromValue(value);
	}
#ifdef VIP_WITH_VTK
	else if (PyObject_HasAttrString(res_object, "__vtk__") || PyObject_HasAttrString(res_object, "__vtkname__")) {
		auto* data = vipVTKFromPython(VipPyObject(res_object));
		if (data->IsA("vtkDataObject"))
			res = vipToVariant(VipVTKObject(static_cast<vtkDataObject*>(data)));
	}
	/* else if (PyObject_HasAttrString(res_object, "__vtk__")) {
		PyObject* obj = PyObject_GetAttrString(res_object, "__vtk__");
		PyObject* arglist = Py_BuildValue("()");
		PyObject* result = PyObject_Call(obj, arglist, nullptr);
		Py_DECREF(arglist);
		Py_DECREF(obj);
		if (result) {
			vtkObjectBase* ptr = ((PyVTKObject*)result)->vtk_ptr;
			if (ptr->IsA("vtkDataObject")) {
#ifdef NDEBUG
				res = QVariant::fromValue(VipVTKObject(static_cast<vtkDataObject*>(ptr)));
#else
				res = QVariant::fromValue(VipVTKObject(static_cast<vtkDataObject*>(ptr)).copy());
#endif
			}
			Py_DECREF(result);
		}
	}
	else if (PyObject_HasAttrString(res_object, "__vtkname__")) {
		PyObject* obj = PyObject_GetAttrString(res_object, "__vtkname__");
		vtkObjectBase* ptr = ((PyVTKObject*)res_object)->vtk_ptr;
		if (ptr->IsA("vtkDataObject")) {
#ifdef NDEBUG
			res = QVariant::fromValue(VipVTKObject(static_cast<vtkDataObject*>(ptr)));
#else
			res = QVariant::fromValue(VipVTKObject(static_cast<vtkDataObject*>(ptr)).copy());
#endif
		}
		Py_DECREF(obj);
	}*/
#endif
	else if (PyIter_Check(res_object)) {
		PyObject* new_object = PyArray_FromAny(res_object, nullptr, 0, 0, NPY_ARRAY_ENSUREARRAY | NPY_ARRAY_C_CONTIGUOUS, nullptr);
		if (new_object) {
			// res = QVariant::fromValue(PyNDArray(new_object).copy());
			res = QVariant::fromValue(vipFromNumpyArray(new_object));
			Py_DECREF(new_object);
		}
	}
	return res;
}

static void* stdToPython(const QVariant& obj)
{
	PyObject* obj_object = nullptr;
	switch (obj.userType()) {
		case QMetaType::Bool:
			obj_object = PyBool_FromLong(obj.toBool());
			break;
		case QMetaType::Char:
		case QMetaType::SChar:
		case QMetaType::UChar:
		case QMetaType::Short:
		case QMetaType::UShort:
		case QMetaType::Int:
		case QMetaType::UInt:
		case QMetaType::Long:
		case QMetaType::ULong:
		case QMetaType::LongLong:
		case QMetaType::ULongLong:
			obj_object = PyLong_FromLongLong(obj.toLongLong());
			break;
		case QMetaType::Float:
		case QMetaType::Double:
			obj_object = PyFloat_FromDouble(obj.toDouble());
			break;
		case QMetaType::QString: {
			const QString in = obj.toString();
			std::vector<wchar_t> str((size_t)in.size(), 0);
			in.toWCharArray(str.data());
			obj_object = PyUnicode_FromWideChar(str.data(), str.size());
			break;
		}
		case QMetaType::QByteArray: {
			const QByteArray ar = obj.toByteArray();
			obj_object = PyByteArray_FromStringAndSize(ar.data(), ar.size());
		}
	}

	// other types (complex and array)
	if (!obj_object) {
		if (obj.userType() == qMetaTypeId<vip_long_double>()) {
			obj_object = PyFloat_FromDouble(obj.value<vip_long_double>());
		}
		else if (obj.userType() == qMetaTypeId<complex_d>()) {
			complex_d comp = obj.value<complex_d>();
			obj_object = PyComplex_FromDoubles(comp.real(), comp.imag());
		}
		else if (obj.userType() == qMetaTypeId<complex_f>()) {
			complex_f comp = obj.value<complex_f>();
			obj_object = PyComplex_FromDoubles(comp.real(), comp.imag());
		}
		else if (obj.userType() == qMetaTypeId<QVariantList>()) {
			const QVariantList lst = obj.value<QVariantList>();
			obj_object = PyList_New(lst.size());
			for (qsizetype i = 0; i < lst.size(); ++i) {
				PyObject* item = (PyObject*)vipVariantToPython(lst[i]);
				if (item)
					PyList_SetItem(obj_object, i, item);
			}
		}
		else if (obj.userType() == qMetaTypeId<QStringList>()) {
			const QStringList lst = obj.value<QStringList>();
			obj_object = PyList_New(lst.size());
			for (qsizetype i = 0; i < lst.size(); ++i) {
				PyObject* item = (PyObject*)vipVariantToPython(lst[i]);
				if (item)
					PyList_SetItem(obj_object, i, item);
			}
		}
		else if (obj.userType() == qMetaTypeId<QVariantMap>()) {
			const QVariantMap map = obj.value<QVariantMap>();
			obj_object = PyDict_New();
			for (auto it = map.begin(); it != map.end(); ++it) {
				PyObject* item = (PyObject*)vipVariantToPython(it.value());
				if (item) {
					std::vector<wchar_t> str((size_t)it.key().size(), 0);
					it.key().toWCharArray(str.data());
					PyDict_SetItem(obj_object, PyUnicode_FromWideChar(str.data(), str.size()), item);
				}
			}
		}
		else if (obj.userType() == qMetaTypeId<VipPointVector>()) {
			const VipPointVector vec = obj.value<VipPointVector>();
			obj_object = (PyObject*)vipPointVectorToPython(vec);
		}
		else if (obj.userType() == qMetaTypeId<VipComplexPointVector>()) {
			const VipComplexPointVector vec = obj.value<VipComplexPointVector>();
			// array of 2 rows (x and y)
			VipNDArrayType<complex_d> ar(vipVector(2, vec.size()));
			for (qsizetype i = 0; i < vec.size(); ++i) {
				ar(vipVector(0, i)) = vec[i].x();
				ar(vipVector(1, i)) = vec[i].y();
			}
			obj_object = (PyObject*)vipVariantToPython(QVariant::fromValue(VipNDArray(ar)));
		}
		else if (obj.userType() == qMetaTypeId<VipIntervalSampleVector>()) {
			const VipIntervalSampleVector vec = obj.value<VipIntervalSampleVector>();
			// list of 2 arrays: values and intervals
			VipNDArrayType<double> values(vipVector(vec.size()));
			VipNDArrayType<double> intervals(vipVector(vec.size() * 2));
			for (qsizetype i = 0; i < vec.size(); ++i) {
				values(vipVector(i)) = vec[i].value;
				intervals(vipVector(i * 2)) = vec[i].interval.minValue();
				intervals(vipVector(i * 2 + 1)) = vec[i].interval.maxValue();
			}
			QVariantList tmp;
			tmp.append(QVariant::fromValue(VipNDArray(values)));
			tmp.append(QVariant::fromValue(VipNDArray(intervals)));
			obj_object = (PyObject*)vipVariantToPython(tmp);
		}
		else if (obj.userType() == qMetaTypeId<VipNDArray>()) {
			const VipNDArray info = obj.value<VipNDArray>();

			if (info.isRGB() && info.shapeCount() == 2) {
				// convert QImage to 3 dims array
				npy_intp shape[20] = { info.shape(0), info.shape(1), 3 };
				std::vector<uchar> image(info.size() * 3);
				const uint* pixels = (const uint*)info.constData();
				for (int i = 0; i < info.size(); ++i) {
					image[i * 3] = qRed(pixels[i]);
					image[i * 3 + 1] = qGreen(pixels[i]);
					image[i * 3 + 2] = qBlue(pixels[i]);
				}
				PyObject* ref = PyArray_SimpleNewFromData(3, shape, NPY_UBYTE, (void*)image.data());
				obj_object = PyArray_NewCopy((PyArrayObject*)ref, NPY_CORDER);
				Py_DECREF(ref);
			}
			else {
				int numpy_type = vipQtToNumpy(info.dataType());
				if (numpy_type >= 0 && info.data()) {
					npy_intp shape[20];
					std::copy(info.shape().begin(), info.shape().end(), shape);
					int nd = info.shape().size();
					PyObject* ref = PyArray_SimpleNewFromData(nd, shape, numpy_type, (void*)info.constData());
					obj_object = PyArray_NewCopy((PyArrayObject*)ref, NPY_CORDER);
					Py_DECREF(ref);
				}
			}
		}
	}

	return obj_object;
}

// Python traceback module
static PyObject* __traceback = nullptr;

QString vipFromPyString(const void* obj)
{
	PyObject* o = (PyObject*)obj;
	if (PyObject* s = PyObject_Str(o)) {
		Py_ssize_t size;
		wchar_t* fname = PyUnicode_AsWideCharString(s, &size);
		QString res = QString::fromWCharArray(fname, size);
		Py_DECREF(s);
		return res;
	}
	return QString();
}

VipPyError::VipPyError(compute_error_t)
{
	if (PyErr_Occurred()) {
		PyObject *ptype, *pvalue, *ptraceback;
		PyErr_Fetch(&ptype, &pvalue, &ptraceback);
		if (!pvalue)
			return;

		if (PyTuple_Check(pvalue) && ptype == PyExc_SyntaxError) {
			// if the error is a SyntaxError, use a different method to retrieve the error info

			char* msg;
			char* file;
			int offset;
			char* text;
			int res = PyArg_ParseTuple(pvalue, "s(siis)", &msg, &file, &line, &offset, &text);
			if (res) {
				// build the filename and traceback

				filename = QString(file);
				traceback = "\tFile '" + filename + ", line " + QString::number(line) + "\n";
				traceback += "\t\t" + QString(text);
				traceback += "\t\t" + QString(offset - 1, QChar(' ')) + "^\n";
				traceback += "SyntaxError: " + QString(msg);
			}
		}
		/**/
		else {
			// build traceback from pvalue
			Py_ssize_t s;
			wchar_t* data = PyUnicode_AsWideCharString(pvalue, &s);
			if (data)
				traceback += QString::fromWCharArray(data, s);

			PyErr_NormalizeException(&ptype, &pvalue, &ptraceback);

			// try to build the traceback from "traceback.format_exception" function

			bool failed = true;
			if (/*PyObject * trace = PyImport_ImportModule("traceback")*/ __traceback) {
				if (PyObject* format_exc = PyObject_GetAttrString(__traceback, "format_exception")) {
					if (PyObject* lst = PyObject_CallFunctionObjArgs(format_exc, ptype, pvalue, ptraceback, nullptr)) {
						traceback.clear();
						Py_ssize_t size = PyList_Size(lst);
						for (int i = 0; i < size; ++i) {
							PyObject* str = PyList_GetItem(lst, i);
							Py_ssize_t s;
							wchar_t* data = PyUnicode_AsWideCharString(str, &s);
							if (data)
								traceback += QString::fromWCharArray(data, s);
						}
						failed = size <= 0;
						Py_DECREF(lst);
					}

					Py_DECREF(format_exc);
				}
			}

			/*if (failed) {
			int r = PyRun_SimpleString("import traceback;traceback.print_exc();tmp_error = traceback.format_exc()");
			if (r == 0) {
			PyObject *m = PyImport_AddModule("__main__");
			PyObject *v = PyObject_GetAttrString(m, "tmp_error");
			if (v) {
			traceback = vipPythonToVariant(v).toString();
			Py_DECREF(v);
			failed = false;
			}
			}
			}*/
			if (failed && strcmp(pvalue->ob_type->tp_name, "SystemError") == 0) {
				if (PyObject* o = PyObject_Str(pvalue)) {
					traceback = "SystemError: " + vipPythonToVariant(o).toString();
					Py_DECREF(o);
				}
			}
		}

		// retrieve the other info based on the traceback

		PyTracebackObject* tstate = (PyTracebackObject*)ptraceback;
		if (nullptr != tstate && nullptr != tstate->tb_frame) {
			auto* frame = tstate->tb_frame;
#if PY_VERSION_HEX < PY_BUILD_VERSION(3, 11, 0)
			line = frame->f_lineno;
			Py_ssize_t size;
			wchar_t* fname = PyUnicode_AsWideCharString(frame->f_code->co_filename, &size);
			filename = QString::fromWCharArray(fname, size);
			wchar_t* funcname = PyUnicode_AsWideCharString(frame->f_code->co_name, &size);
			functionName = QString::fromWCharArray(funcname, size);
#else
			line = PyFrame_GetLineNumber(frame);
			PyCodeObject* code = PyFrame_GetCode(frame);
			Py_ssize_t size;
			wchar_t* fname = PyUnicode_AsWideCharString(code->co_filename, &size);
			filename = QString::fromWCharArray(fname, size);
			wchar_t* funcname = PyUnicode_AsWideCharString(code->co_name, &size);
			functionName = QString::fromWCharArray(funcname, size);
			Py_DECREF(code);
#endif
		}

		if (traceback.isEmpty()) {
			traceback = vipFromPyString(pvalue);
			/*QByteArray v1 = pyToString(ptype).toLatin1();
			QByteArray v2 = pyToString(pvalue).toLatin1();
			QByteArray v3 = pyToString(ptraceback).toLatin1();
			vip_debug("'%s' '%s' '%s'\n", v1.data(), v2.data(), v3.data());
			if (PyObject* s = PyObject_Str(ptraceback)) {
				Py_ssize_t size;
				wchar_t* fname = PyUnicode_AsWideCharString(s, &size);
				traceback = QString::fromWCharArray(fname, size);
				Py_DECREF(s);
			}
			else
				traceback = "Unknown error";*/
		}

		PyErr_Restore(ptype, pvalue, ptraceback);

		if (vip_log_detail::_vip_enable_debug())
			vip_debug("%s\n", toString().toLatin1().data());
	}
}

/// @briefCreate the error object from a Python tuple.
/// The tuple must contain 5 elements: 'Error', traceback, filename, function name, line number.
/// The GIL must be held.
/* VipPyError::VipPyError(void* tuple)
  : line(0)
{
	// create the error object from a tuple.
	// The tuple must contain 5 elements: 'Error', traceback, filename, function name, line number.
	PyObject* t = (PyObject*)(tuple);

	if (PyTuple_Check(t)) {
		int size = PyTuple_GET_SIZE(t);
		if (size != 5)
			return;

		PyObject* error = PyTuple_GET_ITEM(t, 0);
		if (!PyUnicode_Check(error))
			return;

		Py_ssize_t s;
		wchar_t* data = PyUnicode_AsWideCharString(error, &s);
		if (QString::fromWCharArray(data, s) != "Error")
			return;

		// retrieve all information
		PyObject* _trace = PyTuple_GET_ITEM(t, 1);
		PyObject* _filename = PyTuple_GET_ITEM(t, 2);
		PyObject* _funname = PyTuple_GET_ITEM(t, 3);
		PyObject* _line = PyTuple_GET_ITEM(t, 4);

		data = PyUnicode_AsWideCharString(_trace, &s);
		traceback = QString::fromWCharArray(data, s);

		data = PyUnicode_AsWideCharString(_filename, &s);
		filename = QString::fromWCharArray(data, s);

		data = PyUnicode_AsWideCharString(_funname, &s);
		functionName = QString::fromWCharArray(data, s);

		line = PyLong_AsLong(_line);
	}
}*/

bool VipPyError::isNull() const noexcept
{
	return traceback.isEmpty() && line == 0;
}

void VipPyError::printDebug(std::ostream& oss) const
{
	oss << "filename: " << filename.toLatin1().data() << std::endl;
	oss << "functionName: " << functionName.toLatin1().data() << std::endl;
	oss << "line: " << line << std::endl;
	oss << "traceback: \n" << traceback.toLatin1().data() << std::endl;
}

QString VipPyError::toString() const
{
	if (isNull())
		return {};
	std::ostringstream oss;
	printDebug(oss);
	return oss.str().c_str();
}

void VipPyError::clear()
{
	PyErr_Clear();
}

void VipPyError::set(const QString& msg)
{
	PyErr_SetString(PyExc_RuntimeError, msg.toLatin1().data());
}

VipPyObject::VipPyObject(void* obj) noexcept
  : pyobject(obj)
{
	if (obj)
		Py_INCREF(obj);
}

VipPyObject::VipPyObject(void* obj, borrow_t) noexcept
  : pyobject(obj)
{
}
VipPyObject::~VipPyObject() noexcept
{
	if (pyobject) {
		VipGILLocker lock;
		Py_DECREF(pyobject);
	}
}
VipPyObject::VipPyObject(const VipPyObject& other) noexcept
  : pyobject(other.pyobject)
{
	if (pyobject)
		Py_INCREF(pyobject);
}
VipPyObject& VipPyObject::operator=(const VipPyObject& other) noexcept
{
	if (pyobject)
		Py_DECREF(pyobject);
	pyobject = (other.pyobject);
	if (pyobject)
		Py_INCREF(pyobject);
	return *this;
}

VipPyObject::VipPyObject(VipPyObject&& other) noexcept
  : pyobject(other.pyobject)
{
	other.pyobject = nullptr;
}

VipPyObject& VipPyObject::operator=(VipPyObject&& other) noexcept
{
	if (pyobject)
		Py_DECREF(pyobject);
	pyobject = (other.pyobject);
	other.pyobject = nullptr;
	return *this;
}

void* VipPyObject::release() noexcept
{
	void* ret = pyobject;
	pyobject = nullptr;
	return ret;
}

bool VipPyObject::isType() const noexcept
{
	if (pyobject)
		return PyType_Check((PyObject*)pyobject);
	return false;
}

bool VipPyObject::isOfType(const VipPyObject& type) const noexcept
{
	if (pyobject && type.pyobject && PyType_Check((PyObject*)type.pyobject))
		return Py_IS_TYPE((PyObject*)pyobject, (PyTypeObject*)type.pyobject);
	return false;
}

/// @brief Returns the object class Python object
VipPyObject VipPyObject::type() const noexcept
{
	if (PyObject* obj = (PyObject*)pyobject)
		return VipPyObject(Py_TYPE(obj));
	return {};
}

/// @brief Returns the object class name
QString VipPyObject::typeName() const
{
	VipPyObject t = type();
	if (!t)
		return {};
	VipPyObject name(PyType_GetName((PyTypeObject*)t.pyobject), borrow_t{});
	if (name)
		return vipFromPyString(name.pyObject());
	return {};
}

QString VipPyObject::doc() const
{
	auto d = getMember("__doc__");
	if (!d)
		return {};
	return vipFromPyString(d.pyObject());
}

QString VipPyObject::str() const
{
	return vipFromPyString(pyObject());
}

QVariant VipPyObject::toVariant() const
{
	if (!pyobject)
		return {};
	return vipPythonToVariant(pyobject);
}

qsizetype VipPyObject::length() const noexcept
{
	if (!pyobject)
		return 0;

	auto ret = PyObject_Length((PyObject*)pyobject);
	return ret >= 0 ? ret : 0;
}

VipPyObject VipPyObject::at(qsizetype i) const noexcept
{
	if (!pyobject)
		return {};

	VipPyObject key(PyLong_FromLongLong(i), borrow_t{});
	return VipPyObject(PyObject_GetItem((PyObject*)pyobject, (PyObject*)key.pyObject()), borrow_t{});
}

VipPyObject VipPyObject::at(const VipPyObject& key) const noexcept
{
	if (!pyobject)
		return {};
	return VipPyObject(PyObject_GetItem((PyObject*)pyobject, (PyObject*)key.pyObject()), borrow_t{});
}

/// @brief Returns all keys from __dict__
QStringList VipPyObject::members() const
{
	if (isNull())
		return {};

	VipPyObject dict;
	if (PyDict_Check((PyObject*)pyobject))
		dict = VipPyObject(pyobject);
	else
		dict = VipPyObject(PyObject_GenericGetDict((PyObject*)pyobject, nullptr), borrow_t{});
	if (!dict)
		return {};

	VipPyObject keys(PyDict_Keys((PyObject*)dict.pyObject()), borrow_t{});
	if (!keys)
		return {};

	QVariantList lst = vipPythonToVariant(keys.pyObject()).value<QVariantList>();
	QStringList ret;
	for (const QVariant& v : lst)
		ret.push_back(v.toString());
	return ret;
}

VipPyObject VipPyObject::getMember(const char* name) const noexcept
{
	if (isNull())
		return {};

	return VipPyObject(PyObject_GetAttrString((PyObject*)pyObject(), name), borrow_t{});
}

bool VipPyObject::setMember(const char* name, const VipPyObject& value) noexcept
{
	if (isNull())
		return false;

	return PyObject_SetAttrString((PyObject*)pyobject, name, (PyObject*)value.pyObject()) == 0;
}

bool VipPyObject::hasMember(const char* name) noexcept
{
	if (isNull())
		return false;
	return (bool)PyObject_HasAttrString((PyObject*)pyobject, name);
}

bool VipPyObject::delMember(const char* name) noexcept
{
	if (isNull())
		return false;

	return PyObject_DelAttrString((PyObject*)pyobject, name) != -1;
}

VipPyObject VipPyObject::callMember(const char* name, const QVariantList& args, const QVariantMap& kwargs)
{
	if (isNull())
		return {};

	VipPyObject callable = getMember(name);
	if (!callable)
		return {};

	std::vector<VipPyObject> _args(args.size());
	for (qsizetype i = 0; i < args.size(); ++i) {
		_args[(size_t)i] = VipPyObject(vipVariantToPython(QVariant::fromValue(args[i])), borrow_t{});
		if (!_args[(size_t)i])
			return {};
	}

	VipPyObject _kwargs;
	if (kwargs.size()) {
		_kwargs = VipPyObject(vipVariantToPython(QVariant::fromValue(kwargs)), borrow_t{});
		if (!_kwargs)
			return {};
	}

	size_t count = _args.size();
	PyObject** ptr = (PyObject**)_args.data();

	return VipPyObject(PyObject_VectorcallDict((PyObject*)callable.pyObject(), ptr, count, (PyObject*)_kwargs.pyObject()), borrow_t{});
}

VipPyObject VipPyObject::eval(const QString& str)
{
	PyObject* globals = nullptr;
	{
		PyObject* __main__ = PyImport_ImportModule("__main__");
		globals = PyModule_GetDict(__main__);
		Py_DECREF(__main__);
	}
	PyObject* obj = PyRun_String(str.toLatin1().data(), Py_eval_input, globals, globals);
	return VipPyObject(obj, borrow_t{});
}

VipPyObject VipPyObject::import(const QString& module)
{
	return VipPyObject(PyImport_ImportModule(module.toLatin1().data()), borrow_t{});
}

bool vipPyIsSubclass(const VipPyObject& _class, const VipPyObject& parent)
{
	auto issubclass = VipPyObject::eval("issubclass");
	return (issubclass.callMember("__call__", QVariantList() << vipToVariant(_class) << vipToVariant(parent)).toVariant().toBool());
}
bool vipPyIsIODevice(const VipPyObject& _class)
{
	auto typeIODevice = importIODevice().getMember("VipIODevice");
	return vipPyIsSubclass(_class, typeIODevice);
}

VipPyObject vipPythonFromQObject(QObject* obj)
{
	if (!obj)
		return {};

	VipGILLocker lock;
	VipPyClearError clear;
	VipPyError::clear();

	if (!importPyQtOrPySide()) {
		VIP_LOG_ERROR("Failed to load PySide or PyQt module");
		return {};
	}
	auto cpp = importQtCpp();
	if (!cpp) {
		VIP_LOG_ERROR("Failed to load QtCpp module");
		return {};
	}
	VipPyObject qobject_from_address = cpp.getMember("qobject_from_address");
	if (!qobject_from_address) {
		VIP_LOG_ERROR("Failed to retrieve 'qobject_from_address' from QtCpp module");
		return {};
	}
	return qobject_from_address.callMember("__call__", QVariantList() << vipToVariant((std::uint64_t)(std::uintptr_t)obj));
}

QObject* vipQObjectFromPython(const QVariant& obj)
{
	VipPyObjectPtr ptr = obj.value<VipPyObjectPtr>();
	if (!ptr || !*(ptr))
		return nullptr;
	return vipQObjectFromPython(*ptr);
}

QObject* vipQObjectFromPython(const VipPyObject& obj)
{
	if (!obj)
		return nullptr;
	VipGILLocker lock;
	VipPyClearError clear;
	VipPyError::clear();

	if (!importPyQtOrPySide()) {
		VIP_LOG_ERROR("Failed to load PySide or PyQt module");
		return {};
	}
	auto cpp = importQtCpp();
	if (!cpp) {
		VIP_LOG_ERROR("Failed to load QtCpp module");
		return {};
	}

	VipPyObject qobject_address = cpp.getMember("qobject_address");
	if (!qobject_address) {
		VIP_LOG_ERROR("Failed to retrieve 'qobject_address' from QtCpp module");
		return {};
	}

	std::uintptr_t addr = qobject_address.callMember("__call__", QVariantList() << vipToVariant(VipPyObjectPtr(new VipPyObject(obj)))).toVariant().value<std::uintptr_t>();
	if (!addr)
		return nullptr;

	auto ret = (QObject*)addr;

	// We must keep alive the Python object
	ret->setProperty("_vip_PyObject", vipToVariant(VipPyObjectPtr(new VipPyObject(obj))));

	// We must ensure that pure Python slots are protected
	// new VipPyQtWatcher(ret);

	return ret;
}

#ifdef VIP_WITH_VTK

static VipPyObject& importVTKCpp()
{
	importThermavip();
	static VipPyObject cpp = VipPyObject(PyImport_ImportModule("Thermavip.VTKCpp"), borrow_t{});
	return cpp;
}

VipPyObject vipPythonFromVTK(vtkObject* obj)
{
	if (!obj)
		return {};
	VipGILLocker lock;
	VipPyClearError clear;
	VipPyError::clear();

	auto cpp = importVTKCpp();
	if (!cpp) {
		VIP_LOG_ERROR("Failed to load VTKCpp module");
		return {};
	}
	VipPyObject vtkobject_from_address = cpp.getMember("vtkobject_from_address");
	if (!vtkobject_from_address) {
		VIP_LOG_ERROR("Failed to retrieve 'vtkobject_from_address' from VTKCpp module");
		return {};
	}
	auto ret = vtkobject_from_address.callMember("__call__", QVariantList() << vipToVariant((std::uint64_t)(std::uintptr_t)obj));
	return ret;
}

vtkObject* vipVTKFromPython(const QVariant& obj)
{
	VipPyObjectPtr ptr = obj.value<VipPyObjectPtr>();
	if (!ptr || !*(ptr))
		return nullptr;
	return vipVTKFromPython(*ptr);
}

vtkObject* vipVTKFromPython(const VipPyObject& obj)
{
	if (!obj)
		return nullptr;
	VipGILLocker lock;
	VipPyClearError clear;
	VipPyError::clear();

	auto cpp = importVTKCpp();
	if (!cpp) {
		VIP_LOG_ERROR("Failed to load VTKCpp module");
		return {};
	}

	VipPyObject vtkobject_address = cpp.getMember("vtkobject_address");
	if (!vtkobject_address) {
		VIP_LOG_ERROR("Failed to retrieve 'vtkobject_address' from VTKCpp module");
		return {};
	}

	std::uintptr_t addr = vtkobject_address.callMember("__call__", QVariantList() << vipToVariant(VipPyObjectPtr(new VipPyObject(obj)))).toVariant().value<std::uintptr_t>();
	if (!addr)
		return nullptr;

	auto ret = (vtkDataObject*)addr;
	return ret;
}

#endif

// Associate each VipPyLocal instance to a QThread.
// Used to select the right VipPyLocal instance for I/O operations based on sys.stdin, sys.stderr and sys.stdout
static QMap<quint64, VipPyIOOperation*> PyLocalThreads;
static QMutex PyLocalThreadsMutex;

static void registerPyIOOperation(VipPyIOOperation* local)
{
	QMutexLocker locker(&PyLocalThreadsMutex);
	PyLocalThreads[vipPyThreadId()] = local;
}

static void unregisterPyIOOperation(VipPyIOOperation*)
{
	QMutexLocker locker(&PyLocalThreadsMutex);
	PyLocalThreads.remove(vipPyThreadId());
}

static VipPyIOOperation* getCurrentPyIOOperation()
{
	QMutexLocker locker(&PyLocalThreadsMutex);
	auto it = PyLocalThreads.find(vipPyThreadId());
	if (it != PyLocalThreads.end())
		return it.value();
	else
		return nullptr;
}

class PythonRedirect
{
public:
	static PyObject* Stdout_write(PyObject* self, PyObject* args)
	{
		Q_UNUSED(self)
		char* data;
		if (!PyArg_ParseTuple(args, "s", &data))
			return 0;

		VipPyIOOperation* loc = getCurrentPyIOOperation();
		int size = 0;
		Py_BEGIN_ALLOW_THREADS size = (int)strlen(data);
		if (loc)
			loc->__addStandardOutput(QByteArray(data, size));
		else {
			if (VipPyInterpreter::instance()->pyIOOperation())
				VipPyInterpreter::instance()->pyIOOperation()->__addStandardOutput(QByteArray(data, size));
		}
		Py_END_ALLOW_THREADS

		  if (loc) loc->__stopCodeIfNeeded();
		return PyLong_FromSize_t(size);
	}

	static PyObject* Stderr_write(PyObject* self, PyObject* args)
	{
		Q_UNUSED(self)
		char* data;
		if (!PyArg_ParseTuple(args, "s", &data))
			return 0;

		VipPyIOOperation* loc = getCurrentPyIOOperation();
		int size = 0;
		Py_BEGIN_ALLOW_THREADS size = (int)strlen(data);
		if (loc)
			loc->__addStandardError(QByteArray(data, size));
		else {
			if (VipPyInterpreter::instance()->pyIOOperation())
				VipPyInterpreter::instance()->pyIOOperation()->__addStandardError(QByteArray(data, size));
		}
		Py_END_ALLOW_THREADS

		  if (loc) loc->__stopCodeIfNeeded();
		return PyLong_FromSize_t(size);
	}

	static PyObject* Stdin_readline(PyObject* self, PyObject* args)
	{
		Q_UNUSED(self)
		Q_UNUSED(args)
		QByteArray data;
		VipPyIOOperation* loc = getCurrentPyIOOperation();
		Py_BEGIN_ALLOW_THREADS if (loc) data = loc->__readinput();
		else
		{
			if (VipPyInterpreter::instance()->pyIOOperation())
				data = VipPyInterpreter::instance()->pyIOOperation()->__readinput();
		}
		Py_END_ALLOW_THREADS

		  if (loc) loc->__stopCodeIfNeeded();
		PyErr_Clear();
		return PyUnicode_FromString(data.data());
	}
};

static PyMethodDef Redirect_methods[] = {
	{ "out_write", PythonRedirect::Stdout_write, METH_VARARGS, "sys.stdout.write" },
	{ "err_write", PythonRedirect::Stderr_write, METH_VARARGS, "sys.stderr.write" },
	{ "in_readline", PythonRedirect::Stdin_readline, METH_VARARGS, "sys.stdin.readline" },
	{ 0, 0, 0, 0 } // sentinel
};

static struct PyModuleDef Redirect_module = { PyModuleDef_HEAD_INIT,
					      "redirect", /* name of module */
					      nullptr,	  /* module documentation, may be nullptr */
					      -1,	  /* size of per-interpreter state of the module,
								  or -1 if the module keeps state in global variables. */
					      Redirect_methods };

// Export the "redirect" module that defines the redirection functions for standard output, error and input
static PyObject* PyInit_redirect()
{
	static QBasicAtomicInt reg = Q_BASIC_ATOMIC_INITIALIZER(0);
	static PyObject* redirect = nullptr;
	if (reg.loadAcquire())
		return redirect;
	else {
		reg.storeRelease(1);
		redirect = PyModule_Create(&Redirect_module);
		return redirect;
	}
}

struct Event : QEvent
{
	QSharedPointer<bool> alive;
	QSharedPointer<QVariant> result;
	std::function<QVariant()> fun;

	Event(QSharedPointer<bool> v, QSharedPointer<QVariant> res)
	  : QEvent(QEvent::MaxUser)
	  , alive(v)
	  , result(res)
	{
		*alive = true;
	}
	~Event() { *alive = false; }
};

template<class T>
static void execFunction(const T& fun, QVariant& res)
{
	try {
		res = fun();
	}
	catch (const std::exception& e) {
		res = QVariant::fromValue(VipErrorData(e.what()));
	}
	catch (...) {
		res = QVariant::fromValue(VipErrorData("unknown error"));
	}
}

struct EventObject : QObject
{
	virtual bool event(QEvent* evt)
	{
		if (evt->type() == QEvent::MaxUser) {
			Event* e = static_cast<Event*>(evt);
			execFunction(e->fun, *e->result);
			*static_cast<Event*>(evt)->alive = false;
			return true;
		}
		return false;
	}
};
static EventObject* object()
{
	static EventObject inst;
	if (inst.thread() != QCoreApplication::instance()->thread()) {
		inst.moveToThread(QCoreApplication::instance()->thread());
	}
	return &inst;
}

template<class T>
static QVariant execDelayFunction(const T& fun)
{

	if (QThread::currentThread() == QCoreApplication::instance()->thread()) {
		QVariant res;
		execFunction(fun, res);
		return res;
	}
	else {
		QSharedPointer<bool> alive(new bool(true));
		QSharedPointer<QVariant> result(new QVariant());
		Event* evt = new Event(alive, result);
		evt->fun = std::function<QVariant()>(fun);
		QCoreApplication::instance()->postEvent(object(), evt);

		QPointer<VipPyLocal> loc = VipPyLocal::instance(vipPyThreadId());
		while (*alive) {
			if (loc) {
				loc->wait(alive.data(), 50);
				if (loc->isStopping()) {
					return QVariant::fromValue(VipErrorData("STOP signal received"));
				}
			}
			else
				vipSleep(1);
		}
		return *result;
	}
}

static QVariant callRegisteredFunction(const VipFunctionObject& fun, const QVariantList& args, const QVariantMap& kwargs)
{
	VipGILLocker lock;
	return fun.function(args, kwargs);
}
static PyObject* callRegisteredFun(PyObject*, PyObject* args, PyObject* kwargs)
{
	QVariantList lst = vipPythonToVariant(args, true).value<QVariantList>();
	const QVariantMap map = vipPythonToVariant(kwargs, true).value<QVariantMap>();
	QString name = lst[0].toString();
	lst = lst.mid(1);

	QVariant result;
	const VipFunctionObject& obj = vipFindFunction(name);
	if (!obj.isValid()) {
		PyErr_SetString(PyExc_RuntimeError, ("Cannot find function " + name).toLatin1().data());
		return nullptr;
	}

	if (obj.mainThread && QThread::currentThread() != QCoreApplication::instance()->thread()) {

		Py_BEGIN_ALLOW_THREADS result = execDelayFunction([&obj, lst, map, name]() { return callRegisteredFunction(obj, lst, map); });
		Py_END_ALLOW_THREADS
	}
	else {
		execFunction([&obj, &lst, &map]() { return obj.function(lst, map); }, result);
	}

	if (result.userType() == qMetaTypeId<VipErrorData>()) {
		PyErr_SetString(PyExc_RuntimeError, result.value<VipErrorData>().errorString().toLatin1().data());
		return nullptr;
	}
	if (result.userType() == 0) {
		Py_RETURN_NONE;
	}
	PyObject* res = (PyObject*)vipVariantToPython(result);
	if (!res) {
		PyErr_SetString(PyExc_RuntimeError, ("Cannot interpret result of function " + name + ", type is " + QString(result.typeName())).toLatin1().data());
		return nullptr;
	}
	return res;
}

static PyObject* qobject_casts(PyObject*, PyObject* address)
{
	auto* obj = static_cast<QObject*>(PyLong_AsVoidPtr(address));
	if (!obj) {
		if (!PyErr_Occurred())
			PyErr_SetString(PyExc_ValueError, "Expected a non-null QObject address");
		return nullptr;
	}

	PyObject* result = PyList_New(0);
	if (!result)
		return nullptr;

	for (auto* meta = obj->metaObject(); meta; meta = meta->superClass()) {
		const char* name = meta->className();
		void* ptr = obj->qt_metacast(name);
		if (!ptr)
			continue;

		PyObject* item = Py_BuildValue("(sN)", name, PyLong_FromVoidPtr(ptr));
		if (!item || PyList_Append(result, item) < 0) {
			Py_XDECREF(item);
			Py_DECREF(result);
			return nullptr;
		}
		Py_DECREF(item);
	}
	return result;
}

static PyMethodDef Thermavip_methods[] = {
	{ "call_internal_func", (PyCFunction)callRegisteredFun, METH_VARARGS | METH_KEYWORDS, "internal.call_internal_func" },
	{ "qobject_casts", qobject_casts, METH_O, "Return Qt class names and pointer addresses." },
	{ 0, 0, 0, 0 } // sentinel
};

static struct PyModuleDef Thermavip_module = { PyModuleDef_HEAD_INIT,
					       "internal", /* name of module */
					       nullptr,	   /* module documentation, may be nullptr */
					       -1,	   /* size of per-interpreter state of the module,
								   or -1 if the module keeps state in global variables. */
					       Thermavip_methods };

// Export the module that defines the redirection functions for standard output, error and input
void initThermavipModule()
{
	PyObject* thermavip = PyModule_Create(&Thermavip_module);
	PyObject* __main__ = PyImport_ImportModule("__main__");
	PyObject* globals = PyModule_GetDict(__main__);
	Py_DECREF(__main__);
	PyDict_SetItemString(globals, "internal", thermavip);
	PyRun_SimpleString("import builtins;builtins.internal = internal");
}

static bool import_numpy_internal()
{
#ifdef _MSC_VER
	// on Windows, use the standard approach that works most of the time
	if (_import_array() < 0) {
		PyErr_Print();
		return false;
	}
	return true;
#else
	// on Linux, PyCapsule_CheckExact failed for no valid reason.
	// we do the same as _import_array() but without PyCapsule_CheckExact.
	vip_debug("Initialize numpy...\n");
	int numpy = PyRun_SimpleString("import numpy");
	if (numpy == 0)
		vip_debug("numpy module imported\n") else
		{
			vip_debug("Error while importing numpy");
			return false;
		}
	//
	PyObject* _numpy = PyImport_ImportModule("numpy.core.multiarray");
	if (!_numpy) {
		vip_debug("error, nullptr module numpy.core.multiarray\n");
		return false;
	}
	PyObject* c_api = PyObject_GetAttrString(_numpy, "_ARRAY_API");
	Py_DECREF(_numpy);
	if (c_api == nullptr) {
		vip_debug("_ARRAY_API not found\n");
		return false;
	}
	// PyObject* name= PyObject_Bytes(Py_TYPE(c_api));
	// vip_debug("_ARRAY_API type: %s\n",Py_TYPE(c_api)->tp_name);
	/*if (!PyCapsule_CheckExact(c_api)) {
	vip_debug("_ARRAY_API is not PyCapsule object");
	PyErr_SetString(PyExc_RuntimeError, "_ARRAY_API is not PyCapsule object");
	Py_DECREF(c_api);
	return ;
	}*/
	PyArray_API = (void**)PyCapsule_GetPointer(c_api, nullptr);
	vip_debug("numpy properly imported\n");
	return true;
#endif
}

static void setPythonHome(const char* home)
{
	vip_debug("Python home: '%s'\n", home);
	// Using PYTHONHOME only work on Windows
#ifdef WIN32
	qputenv("PYTHONHOME", home);
#endif
}

// Handle Python initialization and finalization
class PythonInit
{
public:
	QString local_pip;
	bool pythonInit;
	PythonInit()
	  : pythonInit(false)
	{

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
		// #pragma warning( pop )
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
		// #pragma GCC diagnostic pop
#elif defined __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated"
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		// #pragma clang diagnostic pop
#endif

		QString python;
		QByteArray python_path;

		vip_debug("python path: %s\n", python_path.data());
		fflush(stdout);

		// init Python
		if (python_path.size()) {
#if !defined(_WIN32) && (defined(__unix__) || defined(__unix) || (defined(__APPLE__) && defined(__MACH__)))
			// PYTHONPATH is required for linux (and probably other unix based OS)
			setenv("PYTHONPATH", python_path.data(), 1);
			setenv("PYTHONHOME", python_path.data(), 1);
#endif
		}
		else {
			QByteArray env = qgetenv("PYTHONHOME");
#ifdef VIP_PYTHONHOME
			if (env.isEmpty()) {
				// VIP_PYTHONHOME specifies an absolute path.
				// We need to translate it (if possible) to a local path from thermavip folder
				// for local Python install (and shipping)
				QByteArray thermavip_folder = QFileInfo(qApp->arguments()[0]).canonicalPath().toLatin1();
				QByteArray python_folder = thermavip_folder + "/" + QFileInfo(VIP_PYTHONHOME).fileName().toLatin1();
				if (QFileInfo(python_folder).exists())
					env = python_folder;
				else
					env = VIP_PYTHONHOME;
			}
#endif
			if (env.isEmpty())
				env = qgetenv("PYTHONPATH");
			vip_debug("python env: %s\n", env.data());
			fflush(stdout);
			if (!env.isEmpty()) {
				python_path = env;
				setPythonHome(env.data());
			}
			else {
				python_path = "./";
				setPythonHome("./");
			}
		}

		Py_Initialize();

		// init threading and acquire lock
#if PY_VERSION_HEX < PY_BUILD_VERSION(3, 9, 0)
		PyEval_InitThreads();
#endif
		threadState = PyThreadState_Get();
		interpreterState = threadState->interp;
		// init path
		const wchar_t* argv[2] = { L"", L"./" };
		PySys_SetArgv(2, const_cast<wchar_t**>(argv));
		// import numpy
		PyRun_SimpleString("import sys");
		if (python_path.size()) {
			if (python_path == "./") {
				// check for miniconda
				QString miniconda = QFileInfo(qApp->arguments()[0]).canonicalPath() + "/miniconda";
				miniconda.replace("\\", "/");
				if (QFileInfo(miniconda).exists()) {
					local_pip = miniconda + "/Scripts/pip";

					python_path = QFileInfo(qApp->arguments()[0]).canonicalPath().toLatin1() + "/miniconda/Lib";

					// for miniconda, add path to Library/bin to PATH
					QByteArray PATH = qgetenv("PATH");
					PATH += (";" + miniconda + "/Library/bin").toLatin1();
					qputenv("PATH", PATH);
				}
				else
					python_path = QFileInfo(qApp->arguments()[0]).canonicalPath().toLatin1() + "/Lib";
			}
			else {
				// check for miniconda
				if (python_path.endsWith("miniconda")) {

					QString miniconda = python_path;

					// for miniconda, add path to Library/bin to PATH
					QByteArray PATH = qgetenv("PATH");
					PATH += ";" + python_path + "/Library/bin";
					qputenv("PATH", PATH);
				}
			}
			// vip_debug("%s\n", python_path.data());
			// for linux only, we need to add manually the site-packages and lib-dynload folders
			PyRun_SimpleString(("sys.path.append('" + python_path + "/site-packages')").data());
			PyRun_SimpleString(("sys.path.append('" + python_path + "/lib-dynload')").data());
			PyRun_SimpleString(("sys.path.append('" + python_path + "')").data());
			// configure matplot lib thermavip backend
			PyRun_SimpleString(("sys.path.append('" + python_path + "/site-packages/matplotlib/backends')").data());
			// add the Python folder in Thermavip directory
			QByteArray pypath = (QFileInfo(qApp->arguments()[0]).canonicalPath() + "/Python").toLatin1();
			PyRun_SimpleString(("sys.path.append('" + pypath + "')").data());
			pypath += "/CppProcessing";
			PyRun_SimpleString(("sys.path.append('" + pypath + "')").data());
		}
		else {
			if (QFileInfo(QFileInfo(qApp->arguments()[0]).canonicalPath() + "/miniconda").exists()) {
				local_pip = QFileInfo(qApp->arguments()[0]).canonicalPath() + "/miniconda/Scripts/pip";
				PyRun_SimpleString("sys.path.append('./miniconda/Lib/site-packages/matplotlib/backends')");
				PyRun_SimpleString("sys.path.append('./miniconda/Lib/site-packages')");
				PyRun_SimpleString("sys.path.append('./miniconda/Python')");
			}
			else {
				PyRun_SimpleString("sys.path.append('./Lib/site-packages/matplotlib/backends')");
				PyRun_SimpleString("sys.path.append('./Lib/site-packages')");
				PyRun_SimpleString("sys.path.append('./Python')");
			}
		}

		// Add potential python-xx/site-packages from installation path (like VTK built with Python wrapper)
		auto dir = QFileInfo(vipAppCanonicalPath()).dir();
		auto dirs = dir.entryInfoList(QStringList(), QDir::NoDotAndDotDot | QDir::Dirs);
		for (const auto& info : dirs) {
			auto name = info.fileName();
			if (name.startsWith("python")) {
				name = info.canonicalPath() + "/" + name + "/site-packages";
				if (QFileInfo(name).exists()) {
					PyRun_SimpleString(("sys.path.append('" + name + "')").toLatin1().data());
				}
			}
		}

		vip_debug("Initialize numpy with python %s...\n", python_path.data());
		// import and configure numpy
		import_numpy_internal();
		vip_debug("Done\n");

		// import and configure matplotlib
		/*PyRun_SimpleString(
			"import matplotlib; matplotlib.use('module://backend_thermavipagg')"
		);*/

		// register standard from/to python converters
		vipRegisterToPythonConverter(stdToPython);
		vipRegisterToVariantConverter(stdToVariant);

		PyObject* __main__ = PyImport_ImportModule("__main__");
		PyObject* globals = PyModule_GetDict(__main__);
		Py_DECREF(__main__);

		PyObject* redirect = PyInit_redirect();
		PyDict_SetItemString(globals, "redirect", redirect);

		int i = PyRun_SimpleString(("import sys; sys.path.append('" + QFileInfo(vipAppCanonicalPath()).canonicalPath() + "/Python')").toLatin1().data());
		i = PyRun_SimpleString("class _Redirect:\n"
				       "    def __init__(self): self.encoding = 'utf-8'\n"
				       "    def fileno(self): return 0\n"
				       "    def clear(self): pass\n"
				       "    def flush(self): pass\n"
				       "    def flush(self): return 0\n");

		i = PyRun_SimpleString("import sys");
		i = PyRun_SimpleString("sys.stdout = _Redirect()");
		i = PyRun_SimpleString("sys.stderr = _Redirect()");
		i = PyRun_SimpleString("sys.stdin = _Redirect();sys.stdin.encoding='cp1252';sys.stdin.errors='strict';");

		i = PyRun_SimpleString("sys.stdout.write = redirect.out_write;"
				       "sys.stderr.write = redirect.err_write;"
				       "sys.stdin.readline = redirect.in_readline;");
		i = PyRun_SimpleString("globals()['_vip_Process']=1");

		if (i != 0) {
			vip_debug("Init Python: an error occured\n");
		}
		else {

			__traceback = PyImport_ImportModule("traceback");
		}

		// TEST
		/* PyRun_SimpleString("import shiboken6");
		printf("Imported shiboken6\n");
		PyRun_SimpleString("import PySide6.QtCore");
		printf("Imported PySide6.QtCore\n");
		PyRun_SimpleString("import PySide6.QtGui");
		printf("Imported PySide6.QtGui\n");
		PyRun_SimpleString("import PySide6.QtWidgets");
		printf("Imported PySide6.QtWidgets\n");*/

		initThermavipModule();

		// release lock
		PyEval_SaveThread();
		pythonInit = true;
		vip_debug("Python initialized\n");

#ifdef _MSC_VER
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined __clang__
#pragma clang diagnostic pop
#endif
	}

public:
	// global PyInterpreterState, used to create PyThreadState objects for each thread
	PyInterpreterState* interpreterState;
	PyThreadState* threadState;

	~PythonInit()
	{
		pythonInit = false;
		__python_closed = true;

		vip_debug("Stop Python...\n");

		// stop all VipPyLocal objects
		QList<VipPyLocal*> locals = VipPyLocal::instances();
		for (int i = 0; i < locals.size(); ++i) {
			locals[i]->stop(true);
		}

		// Since Python 3.11: freeze in Py_Finalize

		// acquire GIL before Py_Finalize() (or crash)
		// bool locked = PyGILState_Check();
		// if (!locked && PyGILState_GetThisThreadState())
		//	PyEval_RestoreThread(PyGILState_GetThisThreadState());
		// Py_Finalize();

		vip_debug("Python stopped\n");
	}

	static PythonInit* instance()
	{
		static PythonInit inst;
		return &inst;
	}
};

void vipPythonInitialize()
{
	PythonInit::instance();
}

static VipGILLocker*& pyThreadLocker()
{
	thread_local VipGILLocker* inst = nullptr;
	return inst;
}

// Global Interpreter Locker mechanism
VipGILLocker::VipGILLocker()
//: state(PyGILState_Check())
{
	// create the PyThreadState for this thread if it does not exist
	/* if (!PyGILState_GetThisThreadState())
		PyThreadState_New(PythonInit::instance()->interpreterState);

	// lock the thread if not already locked
	if (!state)
		PyEval_RestoreThread(PyGILState_GetThisThreadState());*/

	state = PyGILState_Ensure();
	if (state == PyGILState_UNLOCKED)
		pyThreadLocker() = this;
}

VipGILLocker::~VipGILLocker()
{
	// release GIL if previously locked
	/* if (!state)
		PyEval_SaveThread();*/

	PyGILState_Release((PyGILState_STATE)state);
	if (state == PyGILState_UNLOCKED)
		pyThreadLocker() = nullptr;
}

VipGILLocker* VipGILLocker::threadLocker()
{
	return pyThreadLocker();
}

VipGILUnlocker::VipGILUnlocker()
{
#if PY_VERSION_HEX >= 0x03130000
	if (PyThreadState_GetUnchecked())
#else
	if (_PyThreadState_UncheckedGet())
#endif
		state = (PyEval_SaveThread());
}
VipGILUnlocker::~VipGILUnlocker()
{
	if (state)
		PyEval_RestoreThread((PyThreadState*)state);
}

VipNDArray vipFromNumpyArray(void* obj)
{
	PyArrayObject* array = (PyArrayObject*)obj;
	if (obj && PyArray_Check((PyObject*)obj)) {

		int ndims = PyArray_NDIM(array);
		int type = vipNumpyToQt(PyArray_TYPE(array));
		if (type == 0)
			return VipNDArray();
		VipNDArrayShape shape;
		VipNDArrayShape strides;
		if (ndims) {
			shape.resize(ndims);
			strides.resize(ndims);
			npy_intp* sh = PyArray_SHAPE(array);
			std::copy(sh, sh + ndims, shape.data());

			sh = PyArray_STRIDES(array);
			std::copy(sh, sh + ndims, strides.data());

			int type_size = QMetaType(type).sizeOf();
			// numpy strides are in bytes
			for (int i = 0; i < ndims; ++i)
				strides[i] /= type_size;
		}

		void* opaque = PyArray_DATA(array);

		return VipNDArray::makeView(opaque, type, shape, strides).copy();
	}
	return VipNDArray();
}

void VipPyLocal::writeBytesFromProcess()
{
	if (QProcess* p = qobject_cast<QProcess*>(sender())) {
		QByteArray ar = p->readAllStandardOutput();
		QByteArray err = p->readAllStandardError();
		if (!ar.isEmpty())
			__addStandardOutput(ar);
		if (!err.isEmpty())
			__addStandardError(err);
	}
}

bool VipPyLocal::handleMagicCommand(const QString& cmd)
{
	if (cmd.startsWith("%pip") && !PythonInit::instance()->local_pip.isEmpty()) {
		QPointer<QProcess> p = new QProcess(this);
		connect(p, SIGNAL(readyReadStandardOutput()), this, SLOT(writeBytesFromProcess()));
		connect(p, SIGNAL(readyReadStandardError()), this, SLOT(writeBytesFromProcess()));
		connect(p, SIGNAL(finished(int, QProcess::ExitStatus)), p, SLOT(deleteLater()));
		QString c = cmd;
		c.replace("%pip", PythonInit::instance()->local_pip);
		setWriteToProcess(p);
		QStringList args = c.split(" ", VIP_SKIP_BEHAVIOR::SkipEmptyParts);
		p->start(args[0], args.mid(1));
		while (p && p->state() == QProcess::Running) {
			vipProcessEvents(nullptr, 20);
		}
		return true;
		/*QString c;
		c += "import subprocess;";
		QString args = cmd.mid(5); args.remove("\n");
		c += "subprocess.run([\"" + PythonInit::instance()->local_pip + "\", \"" + args + "\"], capture_output = True, shell=True)";
		int id = this->execCode(c);
		this->wait(id);
		return true;*/
	}
	return false;
}

// thread manipulation functions
static std::set<quint64> _stop_threads;
static QMutex _stop_thread_mutex;

static int stopThread(quint64 threadid)
{
	QMutexLocker lock(&_stop_thread_mutex);
	if (_stop_threads.find(threadid) == _stop_threads.end() && threadid > 0) {
		_stop_threads.insert(threadid);
		return PyThreadState_SetAsyncExc(threadid, PyExc_SystemExit);
	}
	return 0;
}

static void threadStopped(quint64 threadid)
{
	QMutexLocker lock(&_stop_thread_mutex);
	_stop_threads.erase(threadid);
}

class PyRunnable;
using PyRunPtr = QSharedPointer<VipBasePyRunnable>;

struct PyRunThread : public QThread
{
	VipPyLocal* local;
	std::deque<PyRunPtr> runnables;

	QMutex mutex;
	QWaitCondition cond;
	quint64 threadId;

	PyRunThread()
	  : local(nullptr)
	  , threadId(0)
	{
	}

	VipPyFuture add(PyRunnable* r);
	void runOneLoop(VipPyLocal*);

	bool waitForRunnable(const PyRunnable*, unsigned long time = ULONG_MAX);

	void run()
	{
		threadId = ::vipPyThreadId();
		if (VipPyLocal* tmp = local) {
			registerPyIOOperation(tmp);
			while (VipPyLocal* loc = local) {
				runOneLoop(loc);
				vipSleep(5);
			}
			unregisterPyIOOperation(tmp);
		}
		threadStopped(threadId);
		threadId = 0;
	}
};

QVariant vipExecPythonCode(const QString& code, VipPyLocal* local)
{
	PyObject* globals = (PyObject*)(local ? local->globalDict() : nullptr);
	if (!globals) {
		PyObject* __main__ = PyImport_ImportModule("__main__");
		globals = PyModule_GetDict(__main__);
		Py_DECREF(__main__);
	}
	PyObject* obj = PyRun_String(code.toLatin1().data(), Py_file_input, globals, globals);
	QVariant result;
	if (obj) {
		result = vipPythonToVariant(obj);
		Py_DECREF(obj);
	}
	else {
		VipPyError error(compute_error_t{});
		if (local)
			static_cast<VipPyIOOperation*>(local)->__addStandardError(error.traceback.toLatin1().data());
		result = QVariant::fromValue(error);
	}
	return result;
}

QVariant vipSendPythonVariable(const QString& name, const QVariant& value, VipPyLocal* local)
{
	PyObject* globals = (PyObject*)(local ? local->globalDict() : nullptr);
	if (!globals) {
		PyObject* __main__ = PyImport_ImportModule("__main__");
		globals = PyModule_GetDict(__main__);
		Py_DECREF(__main__);
	}
	PyObject* obj_object = (PyObject*)vipVariantToPython(value);
	QVariant result;
	if (obj_object) {
		PyDict_SetItemString((PyObject*)local->globalDict(), name.toLatin1().data(), obj_object);
		Py_DECREF(obj_object);
	}
	else {
		VipPyError error(compute_error_t{});
		if(!error)
			error.traceback = "Cannot convert object to Python";
		result = QVariant::fromValue(error);
	}
	return result;
}

QVariant vipRetrievePythonVariable(const QString& name, VipPyLocal* local)
{
	PyObject* globals = (PyObject*)(local ? local->globalDict() : nullptr);
	if (!globals) {
		PyObject* __main__ = PyImport_ImportModule("__main__");
		globals = PyModule_GetDict(__main__);
		Py_DECREF(__main__);
	}
	PyObject* obj = PyDict_GetItemString((PyObject*)local->globalDict(), name.toLatin1().data());
	QVariant result;
	if (obj)
		result = vipPythonToVariant(obj);
	else {
		VipPyError error;
		error.traceback = "Cannot convert object to Python";
		result = QVariant::fromValue(error);
	}
	return result;
}

class PyRunnable : public VipBasePyRunnable
{
public:
	QPointer<PyRunThread> runThread;

	VipPyCommandList commands;
	VipPyCommand command;

	// For all
	QVariant result;

	std::atomic<bool> finished{ false };

	PyRunnable(PyRunThread* runThread)
	  : runThread(runThread)
	{
	}

	void run(VipPyLocal* local)
	{
		VipGILLocker lock;
		PyErr_Clear();

		if (commands.isEmpty()) {
			if (command.type == VipPyCommand::ExecCode)
				result = vipExecPythonCode(command.string, local);
			else if (command.type == VipPyCommand::SendObject)
				result = vipSendPythonVariable(command.string, command.object, local);
			else
				result = vipRetrievePythonVariable(command.string, local);
		}
		else {
			QVariantMap res;
			for (const VipPyCommand& cmd : commands) {
				QVariant r;
				if (cmd.type == VipPyCommand::ExecCode)
					r = vipExecPythonCode(cmd.string, local);
				else if (cmd.type == VipPyCommand::SendObject)
					r = vipSendPythonVariable(cmd.string, cmd.object, local);
				else
					r = vipRetrievePythonVariable(cmd.string, local);

				if (!r.value<VipPyError>().isNull()) {
					result = r;
					goto end;
				}
				res[cmd.buildId()] = r;
			}
			result = QVariant::fromValue(res);
		}

	end:
		finished.store(true);
	}

	bool isFinished() const { return finished.load(std::memory_order_relaxed); }
	bool wait(int milli) const
	{
		if (isFinished())
			return true;
		if (PyRunThread* th = runThread) {
			return th->waitForRunnable(this, milli < 0 ? ULONG_MAX : (unsigned long)milli);
		}
		return false;
	}

	QVariant value(int milli) const
	{
		if (!wait(milli))
			return QVariant::fromValue(VipPyError("Timeout"));
		return result;
	}
};

VipPyFuture PyRunThread::add(PyRunnable* r)
{
	PyRunPtr res(r);
	if (::vipPyThreadId() == this->threadId) {
		// Immediate run
		r->run(this->local);
	}
	else {
		// add the PyRunnable object and compute its ID
		QMutexLocker locker(&mutex);
		runnables.push_back(res);
	}
	return VipPyFuture(res);
}

bool PyRunThread::waitForRunnable(const PyRunnable* r, unsigned long time)
{
	qint64 start = QDateTime::currentMSecsSinceEpoch();

	mutex.lock();

	// wait for it
	while (!r->finished.load()) {
		if (QDateTime::currentMSecsSinceEpoch() - start >= (qint64)time) {
			mutex.unlock();
			return false;
		}
		if (QCoreApplication::instance() && QThread::currentThread() == QCoreApplication::instance()->thread()) {
			mutex.unlock();
			// We need to check this pointer, as it might be destroyed during vipProcessEvents().
			QPointer<PyRunThread> _this = this;
			vipProcessEvents(nullptr, 10); // main thread: process events
			if (!_this.data())
				return false;
			mutex.lock();
		}
		else {
			if (!cond.wait(&mutex, time)) {
				mutex.unlock();
				return false;
			}
		}
	}
	mutex.unlock();
	return true;
}

void PyRunThread::runOneLoop(VipPyLocal* loc)
{
	while (runnables.size()) {
		PyRunPtr current;
		{
			QMutexLocker locker(&mutex);
			current = runnables.front();
			runnables.pop_front();
		}
		static_cast<PyRunnable*>(current.data())->run(loc);
		QMutexLocker locker(&mutex);
		cond.wakeAll();
	}
}

class VipPyLocal::PrivateData
{
public:
	PrivateData()
	  : globals(nullptr)
	  , wait_for_line(false)
	{
	}
	PyObject* globals;

	PyRunThread runThread;

	// If not null, calls to write() will go to the process
	QPointer<QProcess> writeToProcess;

	QByteArray input;
	QByteArray std_output;
	QByteArray std_error;
	QMutex line_mutex;
	QWaitCondition line_cond;
	bool wait_for_line;
};

static QMutex pylocal_mutex;
static QList<VipPyLocal*> pylocal_instances;

VipPyLocal::VipPyLocal(QObject* parent)
  : VipPyIOOperation(parent)
{
	// init python
	PythonInit::instance();
	VIP_CREATE_PRIVATE_DATA();

	VipGILLocker lock;
	PyObject* __main__ = PyImport_ImportModule("__main__");
	d_data->globals = PyModule_GetDict(__main__);
	Py_DECREF(__main__);

	QMutexLocker locker(&pylocal_mutex);
	pylocal_instances.append(this);

	connect(&d_data->runThread, SIGNAL(finished()), this, SLOT(emitFinished()), Qt::DirectConnection);
}

QList<VipPyLocal*> VipPyLocal::instances()
{
	QMutexLocker locker(&pylocal_mutex);
	return pylocal_instances;
}

VipPyLocal* VipPyLocal::instance(quint64 thread_id)
{
	QMutexLocker locker(&pylocal_mutex);
	for (int i = 0; i < pylocal_instances.size(); ++i) {
		if (static_cast<PyRunThread*>(pylocal_instances[i]->thread())->threadId == thread_id)
			return pylocal_instances[i];
	}
	return nullptr;
}

void VipPyLocal::setWriteToProcess(QProcess* p)
{
	d_data->writeToProcess = p;
}
QProcess* VipPyLocal::writeToProcess() const
{
	return d_data->writeToProcess;
}

void VipPyLocal::startInteractiveInterpreter()
{
	this->execCode("import sys\n"
		       "def _prompt(text=''):\n"
		       "  sys.stdout.write(text)\n"
		       "  return sys.stdin.readline()\n"
		       "\n"
		       "import code;code.interact(None,_prompt,globals())");
}

VipPyLocal::~VipPyLocal()
{
	QMutexLocker locker(&pylocal_mutex);
	pylocal_instances.removeOne(this);

	stop(true);
}

bool VipPyLocal::isWaitingForInput() const
{
	return d_data->wait_for_line;
}

bool VipPyLocal::start()
{
	if (__python_closed)
		return false;
	if (!d_data->runThread.local) {
		d_data->runThread.local = this;
		d_data->runThread.start();
		emitStarted();
	}
	return true;
}

void VipPyLocal::stop(bool wait)
{
	if (d_data->runThread.local) {

		d_data->runThread.local = nullptr;
		int res = d_data->runThread.QThread::wait(100);

		// first, stop the current Python code being executed (if any)
		if (d_data->runThread.threadId != 0 && !res) {
			VipGILLocker locker;
			res = stopThread((qint64)d_data->runThread.threadId);
		}

		// stop the interpreter thread
		d_data->runThread.local = nullptr;
		if (wait)
			d_data->runThread.QThread::wait();
	}
}

bool VipPyLocal::__stopCodeIfNeeded()
{
	if (!d_data->runThread.local) {
		return true;
	}
	return false;
}

bool VipPyLocal::isRunning() const
{
	return d_data->runThread.threadId != 0;
}

bool VipPyLocal::isStopping() const
{
	return d_data->runThread.local == nullptr;
}

void* VipPyLocal::globalDict()
{
	return d_data->globals;
}

QThread* VipPyLocal::thread()
{
	return &d_data->runThread;
}

void VipPyLocal::__addStandardOutput(const QByteArray& data)
{
	d_data->std_output += data;
	emitReadyReadStandardOutput();
	vipProcessEvents(nullptr, 50);
}

void VipPyLocal::__addStandardError(const QByteArray& data)
{
	d_data->std_error += data;
	emitReadyReadStandardError();
	vipProcessEvents(nullptr, 50);
}

QByteArray VipPyLocal::__readinput()
{

	QMutexLocker lock(&d_data->line_mutex);
	d_data->input.clear();
	d_data->wait_for_line = true;
	while (d_data->input.isEmpty()) {
		d_data->runThread.runOneLoop(this);
		d_data->line_cond.wait(&d_data->line_mutex, 15);
		if (__stopCodeIfNeeded())
			return QByteArray("exit()\n");
	}
	d_data->wait_for_line = false;
	return d_data->input;
}

QByteArray VipPyLocal::readAllStandardOutput()
{
	QByteArray out = d_data->std_output;
	d_data->std_output.clear();
	return out;
}

QByteArray VipPyLocal::readAllStandardError()
{
	QByteArray err = d_data->std_error;
	d_data->std_error.clear();
	return err;
}

qint64 VipPyLocal::write(const QByteArray& data)
{
	QMutexLocker lock(&d_data->line_mutex);
	if (d_data->writeToProcess) {
		return d_data->writeToProcess->write(data);
	}
	d_data->input = data;
	d_data->line_cond.wakeAll();
	return data.size();
}

QVariant VipPyLocal::execCommand(const VipPyCommand& cmd)
{
	VipGILLocker lock;
	if (cmd.type == VipPyCommand::ExecCode)
		return vipExecPythonCode(cmd.string, this);
	else if (cmd.type == VipPyCommand::SendObject)
		return vipSendPythonVariable(cmd.string, cmd.object, this);
	else
		return vipRetrievePythonVariable(cmd.string, this);
}

QVariant VipPyLocal::execCommands(const VipPyCommandList& cmds)
{
	VipGILLocker lock;
	QVariantMap res;
	for (const VipPyCommand& cmd : cmds) {
		QVariant r;
		if (cmd.type == VipPyCommand::ExecCode)
			r = vipExecPythonCode(cmd.string, this);
		else if (cmd.type == VipPyCommand::SendObject)
			r = vipSendPythonVariable(cmd.string, cmd.object, this);
		else
			r = vipRetrievePythonVariable(cmd.string, this);

		if (!r.value<VipPyError>().isNull())
			return r;

		res[cmd.buildId()] = r;
	}
	return QVariant::fromValue(res);
}

VipPyFuture VipPyLocal::sendCommand(const VipPyCommand& cmd)
{
	PyRunnable* r = new PyRunnable(&d_data->runThread);
	r->command = cmd;
	return d_data->runThread.add(r);
}
VipPyFuture VipPyLocal::sendCommands(const VipPyCommandList& cmds)
{
	PyRunnable* r = new PyRunnable(&d_data->runThread);
	r->commands = cmds;
	return d_data->runThread.add(r);
}

bool VipPyLocal::wait(bool* alive, int msecs)
{
	// wait for a boolean value
	qint64 st = QDateTime::currentMSecsSinceEpoch();
	while (*alive && (msecs < 0 || (QDateTime::currentMSecsSinceEpoch() - st) < msecs)) {

		if (vipPyThreadId() == d_data->runThread.threadId) {
			// if we are in the run thread, run pending runnable
			d_data->runThread.runOneLoop(this);
		}
	}

	return (QDateTime::currentMSecsSinceEpoch() - st) < msecs;
}

/* VipPyCodeObject::VipPyCodeObject()
{
	code = nullptr;
}

VipPyCodeObject::VipPyCodeObject(void* code)
{
	this->code = code;
}

VipPyCodeObject::VipPyCodeObject(const QString& expr, Type type)
{
	VipGILLocker lock;
	PyErr_Clear();
	int eval = Py_file_input;
	if (type == Eval)
		eval = Py_eval_input;
	else if (type == Single)
		eval = Py_single_input;
	code = Py_CompileString(expr.toLatin1().data(), "<input>", eval);
	if (code)
		pycode = expr;
}

VipPyCodeObject::VipPyCodeObject(const VipPyCodeObject& other)
{
	code = other.code;
	if (code) {
		VipGILLocker lock;
		Py_INCREF((PyObject*)(code));
	}
	pycode = other.pycode;
}

VipPyCodeObject::VipPyCodeObject(VipPyCodeObject&& other) noexcept
  : code(other.code)
  , pycode(std::move(other.pycode))
{
	other.code = nullptr;
}

VipPyCodeObject& VipPyCodeObject::operator=(VipPyCodeObject&& other) noexcept
{
	std::swap(code, other.code);
	std::swap(pycode, other.pycode);
	return *this;
}

VipPyCodeObject::~VipPyCodeObject()
{
	if (code) {
		VipGILLocker lock;
		Py_DECREF((PyObject*)(code));
	}
}

VipPyCodeObject& VipPyCodeObject::operator=(const VipPyCodeObject& other)
{
	code = other.code;
	if (code) {
		VipGILLocker lock;
		Py_INCREF((PyObject*)(code));
	}
	pycode = other.pycode;
	return *this;
}*/

void VipPyIOOperation::startInteractiveInterpreter()
{
	this->execCode("import code;code.interact(None,None,globals())");
}

static QStringList classNames(const QString& filename)
{
	// find all Python classes starting with "Thermavip" in given Python file

	QFile fin(filename);
	fin.open(QFile::ReadOnly);

	QStringList res;
	QString ar = fin.readAll();
	QStringList lines = ar.split("\n");
	for (int i = 0; i < lines.size(); ++i) {
		if (lines[i].startsWith("class ")) {
			QStringList elems = lines[i].split(" ", VIP_SKIP_BEHAVIOR::SkipEmptyParts);
			if (elems.size() > 1 && elems[1].startsWith("Thermavip")) {
				QString classname = elems[1];
				int index = classname.indexOf("(");
				if (index >= 0)
					classname = classname.mid(0, index);
				index = classname.indexOf(":");
				if (index >= 0)
					classname = classname.mid(0, index);

				if (classname != "ThermavipPyProcessing") // base class for all processings
					res.append(classname);
			}
		}
	}

	return res;
}

QStringList VipPyInterpreter::addProcessingFile(const QFileInfo& file, const QString& prefix, bool register_processings)
{
	QStringList classnames = classNames(file.canonicalFilePath());
	// No classes starting with 'Thermavip': do not load the file
	if (classnames.size() == 0)
		return QStringList();

	vip_debug("parsed %s, found %s\n", file.canonicalFilePath().toLatin1().data(), classnames.join(", ").toLatin1().data());

	// run the file and extract the class description
	QFile in(file.canonicalFilePath());
	in.open(QFile::ReadOnly);
	QString code = in.readAll();
	// Scanning a directory runs every Python file in it. Say which ones, so that the
	// mechanism is at least visible to the user it runs as.
	VIP_LOG_INFO("Running Python file: " + file.canonicalFilePath());
	VipPyError err = this->execCode(code).value(20000).value<VipPyError>();
	if (!err.isNull()) {
		VIP_LOG_WARNING("Cannot load Python processing: " + file.baseName());
		vip_debug("Python load error: \n%s\n", err.traceback.toLatin1().data());
		return QStringList();
	}

	QString category = prefix.size() ? prefix : "Python";
	QStringList res;

	for (int j = 0; j < classnames.size(); ++j) {
		QString code = "s = " + classnames[j] +
			       ".__doc__\n"
			       "it = " +
			       classnames[j] + "().displayHint()";

		err = this->execCode(code).value(3000).value<VipPyError>();
		if (!err.isNull()) {
			VIP_LOG_WARNING("Cannot load Python processing: " + classnames[j]);
			vip_debug("Python load Python processing: \n%s\n", err.traceback.toLatin1().data());
			return res;
		}
		QVariant doc = this->retrieveObject("s").value(3000);
		QVariant input_tr = this->retrieveObject("it").value(3000);

		if (!input_tr.value<VipPyError>().isNull()) {
			VIP_LOG_WARNING("Cannot load Python processing: " + classnames[j]);
			return res;
		}

		// create the VipProcessingObject::Info object corresponding to this Python class and register it
		// so that it will be available in the video and plot player.

		if (register_processings) {
			QString cname = classnames[j];
			cname.remove("Thermavip");
			VipProcessingObject::Info info(cname, "", category, QIcon(), qMetaTypeId<VipPyProcessing*>());
			info.displayHint = (VipProcessingObject::DisplayHint)input_tr.toInt();
			info.init = cname;
			info.description = doc.toString();
			VipProcessingObject::registerAdditionalInfoObject(info);
			VIP_LOG_INFO("Added Python processing " + cname + " in category " + info.category);
			vip_debug("Added Python processing %s in category %s\n", cname.toLatin1().data(), info.category.toLatin1().data());
		}
		res.push_back(classnames[j]);
	}
	return res;
}

QStringList VipPyInterpreter::addProcessingDirectory(const QString& dir, bool register_processings)
{
	// A relative directory is resolved against the working directory of the process,
	// so starting the application from a folder that happens to hold one of these
	// names ran everything inside it. Only an explicit location is accepted.
	if (QDir::isRelativePath(dir)) {
		VIP_LOG_ERROR("Refusing to run Python from a relative directory: " + dir);
		return QStringList();
	}
	return addProcessingDirectoryInternal(dir, QString(), register_processings);
}

QStringList VipPyInterpreter::addProcessingDirectoryInternal(const QString& dir, const QString& prefix, bool register_processings)
{
	// Inspect a directory (recursive), find all Python files, find all classes starting with Thermavip in these files, and exec these files
	// to add the classes in the global dict.

	vip_debug("inspect %s\n", dir.toLatin1().data());

	QStringList found;

	// keep track of loaded directories for the current global Python interpreter
	QStringList lst = this->property("_vip_dirs").toStringList();
	if (lst.indexOf(QFileInfo(dir).canonicalFilePath()) >= 0)
		return found;
	lst.append(QFileInfo(dir).canonicalFilePath());
	this->setProperty("_vip_dirs", lst);

	QFileInfoList res = QDir(dir).entryInfoList(QDir::NoDotAndDotDot | QDir::Dirs | QDir::Files, QDir::Name);
	for (int i = 0; i < res.size(); ++i) {
		if (res[i].isDir()) {
			found += addProcessingDirectoryInternal(res[i].canonicalFilePath(), prefix.size() ? prefix + "/" + res[i].baseName() : res[i].baseName(), register_processings);
		}
		else if (res[i].suffix() == "py") {
			found += addProcessingFile(res[i], prefix, register_processings);
		}
	}
	return found;
}

/**
 * Lock GIL on construction, unlock on destruction
 */
struct GIL_Lock_Event : QEvent
{
	VipGILLocker lock;
	GIL_Lock_Event()
	  : QEvent((QEvent::Type)(QEvent::MaxUser + 1000))
	{
		// vip_debug("lock GIL\n");fflush(stdout);
	}

	~GIL_Lock_Event()
	{
		// vip_debug("unlock GIL\n");fflush(stdout);
	}
};
VipPyQtWatcher::VipPyQtWatcher(QObject* parent)
  : QObject(parent)
{
	install(parent);
}

VipPyQtWatcher::~VipPyQtWatcher()
{
	for (int i = 0; i < watched.size(); ++i)
		if (watched[i])
			watched[i]->removeEventFilter(this);
}
void VipPyQtWatcher::install(QObject* w)
{
	w->installEventFilter(this);
	watched.append(w);
	QList<QObject*> children = w->findChildren<QObject*>(QString(), Qt::FindDirectChildrenOnly);
	for (int i = 0; i < children.size(); ++i)
		install(children[i]);
}
bool VipPyQtWatcher::eventFilter(QObject* w, QEvent* evt)
{
	if (evt->type() == QEvent::MetaCall) {
		// lock the GIL before calling the slot. It will be unlocked after.
		QCoreApplication::instance()->postEvent(w, new GIL_Lock_Event());
	}
	else if (evt->type() == QEvent::ChildAdded) {
		QObject* c = static_cast<QChildEvent*>(evt)->child();
		if (watched.indexOf(c) < 0)
			install(c);
	}
	return false;
}

class VipPyInterpreter::PrivateData
{
public:
	PrivateData()
	  : lock(QReadWriteLock::Recursive)
	  , dirty(true)
	  , workingDirectory("./")
	  , pyIOOperation(nullptr)
	{
		startupCode = "import numpy as np";
		python = "python";
	}
	// Lock protecting the pyIOOperation
	QReadWriteLock lock;
	bool dirty;
	QString python;
	QVariantMap params;
	QString workingDirectory;
	QString startupCode;
	std::unique_ptr<VipPyIOOperation> pyIOOperation;
	QPointer<QObject> interp;
};

// Session files carry the Python properties of the processings they store, so
// opening one chooses what runs. Refused unless the user has said otherwise.
//
// For now, set to true until we add a dedicated graphical interface.
static std::atomic<bool> _vip_restored_python_allowed{ true };

void vipSetRestoredPythonCodeAllowed(bool allowed)
{
	_vip_restored_python_allowed = allowed;
}
bool vipRestoredPythonCodeAllowed()
{
	return _vip_restored_python_allowed;
}

void vipAllowRestoredPythonCode(VipProcessingObject* obj)
{
	if (obj)
		obj->setFromArchive(false);
}

bool vipCanRunRestoredPythonCode(VipProcessingObject* obj)
{
	if (!obj)
		return true;
	if (!obj->isFromArchive())
		return true;
	return _vip_restored_python_allowed;
}

VipPyInterpreter::VipPyInterpreter(QObject* parent)
  : VipPyIOOperation(parent)
{
	VIP_CREATE_PRIVATE_DATA();
}

VipPyInterpreter::~VipPyInterpreter()
{
	clear();
}

void VipPyInterpreter::setPython(const QString& python)
{
	QWriteLocker ll(&d_data->lock);
	if (python != d_data->python) {
		d_data->python = python;
		d_data->dirty = true;
	}
}
QString VipPyInterpreter::python() const
{
	return d_data->python;
}

void VipPyInterpreter::setParameters(const QVariantMap& params)
{
	QWriteLocker ll(&d_data->lock);
	if (params != d_data->params) {
		d_data->params = params;
		d_data->dirty = true;
	}
}

QVariantMap VipPyInterpreter::parameters() const
{
	return d_data->params;
}

void VipPyInterpreter::setWorkingDirectory(const QString& workingDirectory)
{
	// Normalised, and it has to name a directory that exists: this value also
	// arrives from a session file, where nothing stopped it from being a relative
	// walk upward or a network path.
	const QString clean = QDir::cleanPath(workingDirectory);
	if (clean.isEmpty())
		return;
	if (clean.contains('\n') || clean.contains('\r') || clean.contains('\'')) {
		VIP_LOG_ERROR("Refused a working directory containing a quote or a line break");
		return;
	}
	if (!QFileInfo(clean).isDir()) {
		VIP_LOG_ERROR("Refused a working directory that is not one: " + clean);
		return;
	}

	QWriteLocker ll(&d_data->lock);
	if (QFileInfo(clean) != QFileInfo(d_data->workingDirectory)) {
		d_data->workingDirectory = clean;
		d_data->workingDirectory.replace("\\", "/");
		d_data->dirty = true;
	}
}

QString VipPyInterpreter::workingDirectory() const
{
	return d_data->workingDirectory;
}

void VipPyInterpreter::setStartupCode(const QString& code)
{
	QWriteLocker ll(&d_data->lock);
	if (code != d_data->startupCode) {
		d_data->startupCode = code;
		d_data->dirty = true;
	}
}
QString VipPyInterpreter::startupCode() const
{
	return d_data->startupCode;
}

void VipPyInterpreter::setMainInterpreter(QObject* interp)
{
	QWriteLocker ll(&d_data->lock);
	d_data->interp = interp;
}
QObject* VipPyInterpreter::mainInterpreter() const
{
	return d_data->interp;
}

void VipPyInterpreter::clear()
{
	QWriteLocker ll(&d_data->lock);
	d_data->pyIOOperation.reset();
}

bool VipPyInterpreter::start()
{
	QReadLocker ll(&d_data->lock);
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->start();
	return false;
}

void VipPyInterpreter::stop(bool wait)
{
	QReadLocker ll(&d_data->lock);
	if (!__python_closed && pyIOOperation())
		pyIOOperation()->stop(wait);
}

bool VipPyInterpreter::isRunning() const
{
	QReadLocker ll(&d_data->lock);
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->isRunning();
	return false;
}

bool VipPyInterpreter::isWaitingForInput() const
{
	QReadLocker ll(&d_data->lock);
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->isWaitingForInput();
	return false;
}

bool VipPyInterpreter::wait(bool* alive, int msecs)
{
	QReadLocker ll(&d_data->lock);
	if (__python_closed && pyIOOperation())
		return true;
	return pyIOOperation()->wait(alive, msecs);
}

struct BoolLocker
{
	bool* value;
	BoolLocker(bool& val)
	{
		value = &val;
		val = true;
	}
	~BoolLocker() { *value = false; }
};

VipPyIOOperation* VipPyInterpreter::reset(bool create_new)
{
	if (d_data->pyIOOperation && !d_data->dirty && !create_new)
		return d_data->pyIOOperation.get();

	this->d_data->dirty = false;
	if (this->d_data->pyIOOperation) {
		// avoid a possible issue when trying to stop a VipPyLocal on its own thread (usually during a I/O operation)

		if (VipPyLocal* loc = qobject_cast<VipPyLocal*>(this->d_data->pyIOOperation.get())) {
			if (loc->thread() == QThread::currentThread()) {
				// in this, case, do NOT stop the thread (or it will try to wait on itself).
				// just return the current VipPyLocal and keep the dirty mark.
				this->d_data->dirty = true;
				return this->d_data->pyIOOperation.get();
			}
			else {
				// vip_debug("delete pyIOOperation\n");
				this->d_data->pyIOOperation.reset();
				// vip_debug("nullptr pyIOOperation\n");
			}
		}
		else {
			this->d_data->pyIOOperation.reset();
		}
	}
	this->d_data->pyIOOperation.reset();
	this->d_data->pyIOOperation.reset(new VipPyLocal());

	if (!this->d_data->pyIOOperation->initialize(d_data->params)) {
		this->d_data->pyIOOperation.reset();
		return nullptr;
	}

	connect(this->d_data->pyIOOperation.get(), SIGNAL(readyReadStandardOutput()), this, SLOT(emitReadyReadStandardOutput()), Qt::DirectConnection);
	connect(this->d_data->pyIOOperation.get(), SIGNAL(readyReadStandardError()), this, SLOT(emitReadyReadStandardError()), Qt::DirectConnection);
	connect(this->d_data->pyIOOperation.get(), SIGNAL(started()), this, SLOT(emitStarted()), Qt::DirectConnection);
	connect(this->d_data->pyIOOperation.get(), SIGNAL(finished()), this, SLOT(emitFinished()), Qt::DirectConnection);
	this->d_data->pyIOOperation->start();
	// Sent as an object rather than pasted into the source: the value comes from a
	// session file, and a single apostrophe in it closed the literal and ran the rest
	// as Python in this process.
	if (!d_data->workingDirectory.isEmpty()) {
		this->d_data->pyIOOperation->sendObject("_vip_wd", QVariant(d_data->workingDirectory)).wait();
		this->d_data->pyIOOperation->execCode("import os;os.chdir(_vip_wd)").wait();
	}
	this->d_data->pyIOOperation->execCode(d_data->startupCode).wait();

	// register all files found in the Python directory
	/* this->addProcessingDirectory(vipGetPythonDirectory(), false);
	QString std_path = QFileInfo(vipAppCanonicalPath()).canonicalPath() + "/Python";
	vip_debug("inspect path %s\n", std_path.toLatin1().data());
	this->addProcessingDirectory( std_path, false);*/
	return d_data->pyIOOperation.get();
}

VipPyIOOperation* VipPyInterpreter::pyIOOperation(bool create_new) const
{
	bool is_recursive = false;
	auto* op = pyIOOperationInternal(create_new, &is_recursive);
	if (op && !is_recursive)
		d_data->lock.unlock();
	return op;
}

VipPyIOOperation* VipPyInterpreter::pyIOOperationInternal(bool create_new, bool* is_recursive) const
{
	// Returns current or newly created VipPyIOOperation.
	// The lock is STILL held on return

	if (__python_closed)
		return nullptr;

	// avoid recursive calls to this function
	thread_local bool recurs = false;
	if (recurs) {
		*is_recursive = true;
		return d_data->pyIOOperation.get();
	}
	BoolLocker locker(recurs);

	// Lock for read
	VipPyInterpreter* _this = const_cast<VipPyInterpreter*>(this);
	_this->d_data->lock.lockForRead();

	if (!d_data->pyIOOperation || d_data->dirty || create_new) {
		// Potentially dirty, lock for write
		_this->d_data->lock.unlock();
		_this->d_data->lock.lockForWrite();
		try {
			return _this->reset(create_new);
		}
		catch (...) {
			_this->d_data->lock.unlock();
			return nullptr;
		}
	}

	return _this->d_data->pyIOOperation.get();
}

QByteArray VipPyInterpreter::readAllStandardOutput()
{
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->readAllStandardOutput();
	return QByteArray();
}

QByteArray VipPyInterpreter::readAllStandardError()
{
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->readAllStandardError();
	return QByteArray();
}

qint64 VipPyInterpreter::write(const QByteArray& data)
{
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->write(data);
	return 0;
}

QVariant VipPyInterpreter::execCommand(const VipPyCommand& cmd)
{
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->execCommand(cmd);
	return QVariant::fromValue(VipPyError("nullptr VipPyInterpreter"));
}
QVariant VipPyInterpreter::execCommands(const VipPyCommandList& cmds)
{
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->execCommands(cmds);
	return QVariant::fromValue(VipPyError("nullptr VipPyInterpreter"));
}

VipPyFuture VipPyInterpreter::sendCommand(const VipPyCommand& cmd)
{
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->sendCommand(cmd);
	return VipPyFuture();
}
VipPyFuture VipPyInterpreter::sendCommands(const VipPyCommandList& cmds)
{
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->sendCommands(cmds);
	return VipPyFuture();
}

bool VipPyInterpreter::handleMagicCommand(const QString& cmd)
{
	if (!__python_closed && pyIOOperation())
		return pyIOOperation()->handleMagicCommand(cmd);
	return false;
}

void VipPyInterpreter::printOutput()
{
	std::cout << readAllStandardOutput().data();
	std::cout.flush();
}

void VipPyInterpreter::printError()
{
	std::cerr << readAllStandardError().data();
	std::cerr.flush();
}

void VipPyInterpreter::startInteractiveInterpreter()
{
	if (!__python_closed && pyIOOperation())
		pyIOOperation()->startInteractiveInterpreter();
}

VipPyInterpreter* VipPyInterpreter::instance()
{
	static VipPyInterpreter inst;
	return &inst;
}

using EvalResultType = QPair<QString, QString>;

static const QString eval_code = "def eval_code(code) :\n"
				 "    import traceback\n"
				 "    try :\n"
				 "        res = eval(code)\n"
				 "        if res is None : return ('', '')\n"
				 "        else : return (str(res), '')\n"
				 "    except SyntaxError as e :\n"
				 "        try :\n"
				 "            exec(code, globals(), globals())\n"
				 "            return ('', '')\n"
				 "        except :\n"
				 "            return ('', traceback.format_exc())\n"
				 "\n";

static EvalResultType evalPythonCode(const QString& code)
{
	static bool init = false;
	VipGILLocker lock;
	if (!init) {
		PyRun_SimpleString(eval_code.toLatin1().data());
		init = true;
	}

	QChar str;
	if (code.contains('"'))
		str = '\'';
	else
		str = '"';

	QString to_exec = QString("tmp=eval_code(") + str + code + str + QString(")");
	vip_debug("%s\n", to_exec.toLatin1().data());

	PyRun_SimpleString(to_exec.toLatin1().data());

	PyObject* __main__ = PyImport_ImportModule("__main__");
	PyObject* globals = PyModule_GetDict(__main__);
	Py_DECREF(__main__);
	PyObject* obj = PyDict_GetItemString(globals, "tmp");
	QVariantList lst = vipPythonToVariant(obj).value<QVariantList>();
	if (lst.size() == 2) {
		return EvalResultType(lst[0].toString(), lst[1].toString());
	}
	return EvalResultType();
}

struct _Event : QEvent
{
	QSharedPointer<bool> alive;
	QSharedPointer<EvalResultType> result;
	QString code;
	_Event(QSharedPointer<bool> v, QSharedPointer<EvalResultType> res)
	  : QEvent(QEvent::MaxUser)
	  , alive(v)
	  , result(res)
	{
		*alive = true;
	}
	~_Event() { *alive = false; }
};
struct _EventObject : QObject
{
	virtual bool event(QEvent* evt)
	{
		if (evt->type() == QEvent::MaxUser) {
			// exec string
			*static_cast<_Event*>(evt)->result = evalPythonCode(static_cast<_Event*>(evt)->code);
			*static_cast<_Event*>(evt)->alive = false;
			return true;
		}
		return false;
	}
};
static _EventObject* eventObject()
{
	static _EventObject inst;
	if (inst.thread() != QCoreApplication::instance()->thread())
		inst.moveToThread(QCoreApplication::instance()->thread());
	return &inst;
}

EvalResultType VipPyLocal::evalCodeMainThread(const QString& code)
{

	if (QThread::currentThread() == QCoreApplication::instance()->thread()) {
		return evalPythonCode(code);
	}
	else {
		QSharedPointer<bool> alive(new bool(true));
		QSharedPointer<EvalResultType> result(new EvalResultType());
		_Event* evt = new _Event(alive, result);
		evt->code = code;
		QCoreApplication::instance()->postEvent(eventObject(), evt);
		QPointer<VipPyLocal> loc = VipPyLocal::instance(vipPyThreadId());
		while (*alive) {
			if (loc) {
				loc->wait(alive.data(), 50);
				if (loc->isStopping())
					return EvalResultType("", "STOP signal received");
			}
		}
		return *result;
	}
}
