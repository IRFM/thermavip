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

#ifdef _MSC_VER
#include <corecrt.h>
#endif

#ifdef _DEBUG
#define VIP_HAS_DEBUG
#undef _DEBUG
extern "C" {
#include "Python.h"
}
#else
extern "C" {
#include "Python.h"
}
#endif

#ifdef VIP_HAS_DEBUG
#define _DEBUG
// #ifdef _MSC_VER
//  Bug https://github.com/microsoft/onnxruntime/issues/9735
// #define _STL_CRT_SECURE_INVALID_PARAMETER(expr) _CRT_SECURE_INVALID_PARAMETER(expr)
// #endif
#endif

#include "VipLogging.h"
#include "VipPyProcessing.h"
#include "VipPyRegisterProcessing.h"
#include "VipArchive.h"

#include <QPointer>
#include <qcoreapplication.h>

static int registerPyProcessingPtr()
{
	qRegisterMetaType<VipPyProcessingPtr>();
	return 0;
}
static int _registerPyProcessingPtr = vipStaticInit("registerPyProcessingPtr", registerPyProcessingPtr);

void VipPyBaseProcessing::newError(const VipErrorData& error)
{
	VipBaseDataFusion::newError(error);
	if (QObject* interp = VipPyInterpreter::instance()->mainInterpreter())
		QMetaObject::invokeMethod(interp, "showAndRaise", Qt::QueuedConnection);
}

class VipPyFunctionProcessing::PrivateData
{
public:
	PyObject* function;
	VipPyError lastError;
	uint maxExecutionTime;
};

VipPyFunctionProcessing::VipPyFunctionProcessing()
{
	VIP_CREATE_PRIVATE_DATA();
	d_data->function = nullptr;
	d_data->maxExecutionTime = 5000;
}
VipPyFunctionProcessing::~VipPyFunctionProcessing()
{
	if (d_data->function) {
		VipGILLocker lock;
		Py_DECREF(d_data->function);
	}
}

bool VipPyFunctionProcessing::acceptInput(int, const QVariant& v) const
{
	if (v.userType() == qMetaTypeId<VipNDArray>())
		return true;
	else if (v.userType() == qMetaTypeId<VipPointVector>())
		return true;
	else if (v.userType() == qMetaTypeId<VipComplexPointVector>())
		return true;
	return v.canConvert<QString>();
}

void VipPyFunctionProcessing::setFunction(void* pyobject)
{
	VipGILLocker lock;
	if (d_data->function)
		Py_DECREF(d_data->function);
	d_data->function = (PyObject*)pyobject;
	if (d_data->function)
		Py_INCREF(d_data->function);
}
void* VipPyFunctionProcessing::function() const
{
	return d_data->function;
}

void VipPyFunctionProcessing::mergeData(int, int)
{
	const QVector<VipAnyData> in = inputs();
	if (in.size() != 1) {
		setError("wrong input count (should be 1)");
		return;
	}
	VipAnyData out = create(in.size() ? in.first().data() : QVariant());

	if (!d_data->function) {
		outputAt(0)->setData(out);
		return;
	}

	// get the current data units and names
	QStringList units;
	QStringList names;
	for (int i = 0; i < in.size(); ++i) {
		units << in[i].xUnit() << in[i].yUnit() << in[i].zUnit();
		names << in[i].name();
	}

	// send function
	{
		VipGILLocker lock;
		PyObject* main_module = PyImport_ImportModule("__main__");
		if (!main_module) {
			// The import can fail, and both calls below dereference their argument.
			PyErr_Clear();
			setError("cannot access the Python __main__ module", VipProcessingObject::WrongInput);
			outputAt(0)->setData(out);
			return;
		}
		// A borrowed reference, valid only while the module is: release the module
		// after using it, not before.
		PyObject* globals = PyModule_GetDict(main_module);
		int r = PyDict_SetItemString(globals, "fun", d_data->function);
		Py_DECREF(main_module);
		if (r != 0) {
			d_data->lastError = VipPyError(compute_error_t{});
			if (!d_data->lastError.isNull()) {
				vip_debug("err: %s\n", d_data->lastError.traceback.toLatin1().data());
				setError("cannot send objects to the Python interpreter", VipProcessingObject::WrongInput);
				outputAt(0)->setData(out);
				return;
			}
		}
	}

	// find output player
	// QList<VipAbstractPlayer*> players = VipAbstractPlayer::findOutputPlayers(this);
	// int player = players.size() ? VipUniqueId::id(VipBaseDragWidget::fromChild(players.first())) : 0;

	VipPyCommandList cmds;
	cmds << vipCSendObject("names", names) << vipCSendObject("units", units) << vipCSendObject("input_count", in.size()) << vipCSendObject("this", in[0].data())
	     << vipCSendObject("attributes", in[0].attributes()) << vipCSendObject("stylesheet", QString()) << vipCExecCode("this = fun(this)", "code") << vipCRetrieveObject("names")
	     << vipCRetrieveObject("units") << vipCRetrieveObject("this") << vipCRetrieveObject("attributes") << vipCRetrieveObject("stylesheet");
	QVariant ret = VipPyInterpreter::instance()->sendCommands(cmds).value(d_data->maxExecutionTime);

	d_data->lastError = ret.value<VipPyError>();
	if (!d_data->lastError.isNull()) {
		vip_debug("err: %s\n", d_data->lastError.traceback.toLatin1().data());
		setError(d_data->lastError.traceback);
		if (in.size() == 1)
			outputAt(0)->setData(out);
		return;
	}

	const QVariantMap out_vars = ret.value<QVariantMap>();
	QVariant value = out_vars["this"];

	// output conversion
	// specific cases: VipNDArray to VipPointVector and VipNDArray to VipComplexPointVector
	bool input_is_vector = (in[0].data().userType() == qMetaTypeId<VipPointVector>() || in[0].data().userType() == qMetaTypeId<VipComplexPointVector>());
	if (input_is_vector && value.userType() == qMetaTypeId<VipNDArray>()) {
		const VipNDArray ar = value.value<VipNDArray>();
		if (ar.shapeCount() == 2 && ar.shape(0) == 2) {
			// convert back to VipPointVector or VipComplexPointVector
			if (ar.dataType() == qMetaTypeId<complex_d>() || ar.dataType() == qMetaTypeId<complex_f>())
				value = QVariant::fromValue(value.value<VipComplexPointVector>());
			else
				value = QVariant::fromValue(value.value<VipPointVector>());
		}
	}

	out.setData(value);

	// grab the units
	value = out_vars["units"];
	QVariantList vunits = value.value<QVariantList>();
	if (vunits.size() > 2) {
		out.setXUnit(vunits[0].toString());
		out.setYUnit(vunits[1].toString());
		out.setZUnit(vunits[2].toString());
	}

	QString stylesheet = out_vars["stylesheet"].toString();
	out.setAttribute("stylesheet", stylesheet);
	outputAt(0)->setData(out);
}

class VipPyProcessing::PrivateData
{
public:
	PrivateData()
	  : maxExecutionTime(5000)
	  , minDims(-1)
	  , maxDims(-1)
	  , need_resampling(true)
	  , need_same_type(true)
	  , need_same_sub_type(false)
	  , minInputCount(1)
	  , maxInputCount(10)
	{
	}
	int maxExecutionTime;
	VipPyError lastError;
	QString std_proc_name;
	QVariant initialize;
	QVariantMap stdProcessingParameters;
	QList<Parameter> extractParameters;
	QString lastExecutedCode;
	VipProcessingObject::Info info;
	int minDims, maxDims;
	bool need_resampling;
	bool need_same_type;
	bool need_same_sub_type;
	int minInputCount, maxInputCount;
};

VipPyProcessing::VipPyProcessing(QObject* parent)
  : VipPyBaseProcessing(parent)
{
	VIP_CREATE_PRIVATE_DATA();
	d_data->lastError.traceback = "Uninitialized";
	propertyAt(1)->setData(QString());
	topLevelInputAt(0)->toMultiInput()->setMinSize(1);
	topLevelInputAt(0)->toMultiInput()->resize(1);
	setWorkOnSameObjectType(d_data->need_same_type);
	setSameDataType(d_data->need_same_type);
	setResampleEnabled(d_data->need_same_sub_type, true);
}

VipPyProcessing::~VipPyProcessing() {}

void VipPyProcessing::setMaxExecutionTime(int milli)
{
	d_data->maxExecutionTime = milli;
	emitProcessingChanged();
}

int VipPyProcessing::maxExecutionTime()
{
	return d_data->maxExecutionTime;
}

VipPyError VipPyProcessing::lastError() const
{
	return d_data->lastError;
}

QVariant VipPyProcessing::initializeProcessing(const QVariant& v)
{
	d_data->initialize = v;
	if (VipPyProcessingPtr ptr = v.value<VipPyProcessingPtr>()) {
		// initialize from a VipPyProcessingPtr
		topLevelInputAt(0)->toMultiInput()->resize(1);
		propertyName("code")->setData(ptr->propertyName("code")->data());
		propertyName("Time_range")->setData(ptr->propertyName("Time_range")->data());
		return QVariant(true);
	}
	else {
		// initialize the processing based on the Python class name, without the prefix 'Thermavip'
		return QVariant::fromValue(setStdPyProcessingFile(d_data->initialize.toString()));
	}
}

QList<VipProcessingObject*> VipPyProcessing::directSources() const
{
	QList<VipProcessingObject*> res = VipProcessingObject::directSources();
	for (auto it = d_data->stdProcessingParameters.begin(); it != d_data->stdProcessingParameters.end(); ++it) {
		QVariant value = it.value();
		if (value.userType() == qMetaTypeId<VipOtherPlayerData>()) {
			if (VipProcessingObject* obj = value.value<VipOtherPlayerData>().processing())
				if (obj != this && res.indexOf(obj) < 0)
					res.append(obj);
		}
	}
	return res;
}

void VipPyProcessing::setStdProcessingParameters(const QVariantMap& args, const VipNDArray& ar, VipPyCommandList* cmds)
{
	// for a standard processing (Py file in vipGetPythonDirectory()), set the processing class parameters.
	// this will call the processing memeber 'setParameters'.

	// Keep them whatever happens. This returned before storing them, so opening a
	// session on a machine where the Python class is not installed dropped the
	// parameters, and saving the session again wrote the empty map back: the
	// settings were lost by opening and re-saving, without a word.
	d_data->stdProcessingParameters = args;
	d_data->extractParameters.clear();

	if (d_data->std_proc_name.isEmpty())
		return;

	// Names and values used to be pasted into the source of the call. Both come
	// out of a session file, where a closing parenthesis or a newline in either
	// ended the call and ran the rest as top level Python. They travel as one
	// object now, so the source holds nothing but generated identifiers.
	QVariantMap kwargs;
	for (QVariantMap::iterator it = d_data->stdProcessingParameters.begin(); it != d_data->stdProcessingParameters.end(); ++it) {
		// for 'other' type, send the object before in the 'other' variable
		if (it.value().userType() == qMetaTypeId<VipOtherPlayerData>()) {
			VipOtherPlayerData other = it.value().value<VipOtherPlayerData>();
			QVariant value = other.data().data();

			// if the data is an array, resize it based on ar
			const VipNDArray d = value.value<VipNDArray>();
			if (!d.isEmpty() && d.shapeCount() == ar.shapeCount() && (other.isDynamic() || other.shouldResizeArray())) {
				VipNDArray resized = d.resize(ar.shape());
				value = QVariant::fromValue(resized);
			}

			// send 'other' that will be passed in **kwargs
			if (!cmds)
				VipPyInterpreter::instance()->sendObject("other", value).wait(5000);
			else
				cmds->push_back(vipCSendObject("other", value));
			kwargs.insert(it.key(), value);
		}
		else {
			QVariant value = it.value();
			// Older sessions, and the editor before it stopped doing so, stored text
			// parameters already quoted, because the value went into the source.
			if (value.userType() == QMetaType::QString) {
				const QString s = value.toString();
				if (s.size() > 1 && s.startsWith(QLatin1Char('\'')) && s.endsWith(QLatin1Char('\'')))
					value = s.mid(1, s.size() - 2);
			}
			kwargs.insert(it.key(), value);
		}
	}

	// set the parameters if required
	if (!kwargs.isEmpty()) {
		const QString id = QString::number(qint64(this));
		const QString argsvar = "args" + id;
		const QString code = "pr = procs[" + id +
				     "]\n"
				     "pr.setParameters(**" +
				     argsvar + ")\n";

		if (!cmds) {
			VipPyInterpreter::instance()->sendObject(argsvar, QVariant::fromValue(kwargs)).wait(5000);
			VipPyInterpreter::instance()->execCode(code).wait(5000);
		}
		else {
			cmds->push_back(vipCSendObject(argsvar, QVariant::fromValue(kwargs)));
			cmds->push_back(vipCExecCode(code, "code"));
		}
	}
}

QVariantMap VipPyProcessing::stdProcessingParameters() const
{
	return d_data->stdProcessingParameters;
}

QList<VipPyProcessing::Parameter> VipPyProcessing::extractStdProcessingParameters()
{
	// extract the processing class parameters defined with the member 'parameters()'
	// See "ThermavipPyProcessing' Python class for more details
	if (d_data->extractParameters.size())
		return d_data->extractParameters;
	else if (d_data->std_proc_name.isEmpty()) {
		return QList<VipPyProcessing::Parameter>();
	}

	QString id = QString::number(qint64(this));
	QString code = "try: pr = procs[" + id +
		       "]\n"
		       "except: pr= Thermavip" +
		       d_data->std_proc_name +
		       "()\n"
		       "tmp = pr.parameters()";

	VipPyError err = VipPyInterpreter::instance()->execCode(code).value(5000).value<VipPyError>();
	if (!err.isNull()) {
		vip_debug("err: %s\n", err.traceback.toLatin1().data());
		return QList<Parameter>();
	}
	QVariant v = VipPyInterpreter::instance()->retrieveObject("tmp").value(5000);
	if (!v.value<VipPyError>().isNull()) {
		vip_debug("err: %s\n", v.value<VipPyError>().traceback.toLatin1().data());
		return QList<Parameter>();
	}
	QList<Parameter> res;
	QVariantMap map = v.value<QVariantMap>();
	for (QVariantMap::iterator it = map.begin(); it != map.end(); ++it) {
		QString name = it.key();
		QVariant v = it.value();
		QVariantList lst = v.value<QVariantList>();
		if (lst.size() == 0)
			lst << v;

		if (lst.size()) {
			Parameter p;
			p.name = name;
			p.type = lst[0].toString();
			if (lst.size() > 1)
				p.defaultValue = lst[1].toString();
			if (p.type == "int" || p.type == "bool" || p.type == "float") {
				if (lst.size() > 2)
					p.min = lst[2].toString();
				if (lst.size() > 3)
					p.max = lst[3].toString();
				if (lst.size() > 4)
					p.step = lst[4].toString();
				res << p;
			}
			else if (p.type == "str") {
				for (int i = 2; i < lst.size(); ++i)
					p.enumValues.append(lst[i].toString());
				res << p;
			}
			else if (p.type == "other") {
				res << p;
			}
		}
	}

	return d_data->extractParameters = res;
}

bool VipPyProcessing::acceptInput(int, const QVariant& v) const
{
	if (d_data->minDims < 0)
		return true;

	if (v.userType() == qMetaTypeId<VipNDArray>()) {
		int shapeCount = v.value<VipNDArray>().shapeCount();
		return shapeCount >= d_data->minDims && shapeCount <= d_data->maxDims;
	}
	else if (v.userType() == qMetaTypeId<VipPointVector>())
		return 1 >= d_data->minDims && 1 <= d_data->maxDims;
	else if (v.userType() == qMetaTypeId<VipComplexPointVector>())
		return 1 >= d_data->minDims && 1 <= d_data->maxDims;
	return v.canConvert<QString>();
}

VipPyProcessing::DisplayHint VipPyProcessing::displayHint() const
{
	if (d_data->std_proc_name.size())
		return d_data->info.displayHint;
	return InputTransform;
}

VipPyProcessing::Info VipPyProcessing::info() const
{
	if (d_data->info.metatype == 0) {
		if (d_data->std_proc_name.size()) {
			const QList<VipProcessingObject::Info> infos = additionalInfoObjects();
			for (int i = 0; i < infos.size(); ++i)
				if (infos[i].classname == d_data->std_proc_name) {
					const_cast<VipPyProcessing::Info&>(d_data->info) = infos[i];
					break;
				}
		}
		else if (VipPyProcessingPtr ptr = d_data->initialize.value<VipPyProcessingPtr>()) {
			const QList<VipProcessingObject::Info> infos = additionalInfoObjects();
			for (int i = 0; i < infos.size(); ++i)
				if (infos[i].init.value<VipPyProcessingPtr>() == ptr) {
					const_cast<VipPyProcessing::Info&>(d_data->info) = infos[i];
					break;
				}
		}
		else
			const_cast<VipPyProcessing::Info&>(d_data->info) = VipProcessingObject::info();
	}
	return d_data->info;
}

bool VipPyProcessing::registerThisProcessing(const QString& category, const QString& name, const QString& description, bool overwrite)
{
	if (name.isEmpty())
		return false;

	VipProcessingObject::Info info = this->info();
	info.classname = name;
	info.category = category.split("/", VIP_SKIP_BEHAVIOR::SkipEmptyParts).join("/"); // remove empty strings
	info.description = description;
	info.displayHint = VipProcessingObject::InputTransform;

	VipPyProcessingPtr init(new VipPyProcessing());
	init->topLevelInputAt(0)->toMultiInput()->resize(1);
	init->propertyName("code")->setData(this->propertyName("code")->data());
	init->propertyName("Time_range")->setData(this->propertyName("Time_range")->data());
	info.init = QVariant::fromValue(init);

	// check if already registerd
	if (!overwrite) {
		QList<VipProcessingObject::Info> infos = additionalInfoObjects();
		for (int i = 0; i < infos.size(); ++i) {
			if (infos[i].classname == name && infos[i].category == info.category)
				return false;
		}
	}
	else {
		VipProcessingObject::removeInfoObject(info);
	}
	// register processing info
	registerAdditionalInfoObject(info);

	return VipPyRegisterProcessing::saveCustomProcessings();
}

bool VipPyProcessing::setStdPyProcessingFile(const QString& proc_name)
{
	// check if the processing is registerd
	QList<VipProcessingObject::Info> infos = VipProcessingObject::additionalInfoObjects();
	bool found = false;
	for (int i = 0; i < infos.size(); ++i)
		if (infos[i].classname == proc_name) {
			found = true;
			break;
		}
	if (!found)
		return false;

	// update the procs dict
	QString id = QString::number(qint64(this));
	QString exec = "#create dictionary of processings\n"
		       "try :\n"
		       " _procs = dict(procs)\n"
		       "except :\n"
		       " procs = dict()\n"
		       "pr = procs[" +
		       id + "] = Thermavip" + proc_name +
		       "()\n"
		       "dims = pr.dims()\n"
		       "need_resampling = True\n"
		       "need_same_type = True\n"
		       "need_same_sub_type = False\n"
		       "input_count = (1,1)\n"
		       "try:\n"
		       "  need_same_type = pr.needSameType()\n"
		       "  need_same_sub_type = pr.needSameSubType()\n"
		       "  input_count = pr.inputCount()\n"
		       "  need_resampling = pr.needResampling()\n"
		       "except Exception as e: pass";

	// Unlock the GIL if necessary
	VipGILUnlocker unlock;

	VipPyError err = VipPyInterpreter::instance()->execCode(exec).value(5000).value<VipPyError>();
	if (!err.isNull()) {
		vip_debug("err: %s\n", err.traceback.toLatin1().data());
	}

	// retrieve the valid dimensions
	QVariant v = VipPyInterpreter::instance()->retrieveObject("dims").value(2000);
	QVariantList dims = v.value<QVariantList>();
	if (dims.size() == 2) {
		d_data->minDims = dims[0].toInt();
		d_data->maxDims = dims[1].toInt();
	}

	// retrieve other class parameters
	d_data->need_resampling = VipPyInterpreter::instance()->retrieveObject("need_resampling").value(2000).toBool();
	d_data->need_same_type = VipPyInterpreter::instance()->retrieveObject("need_same_type").value(2000).toBool();
	d_data->need_same_sub_type = VipPyInterpreter::instance()->retrieveObject("need_same_sub_type").value(2000).toBool();
	QVariantList lst = VipPyInterpreter::instance()->retrieveObject("input_count").value(2000).value<QVariantList>();
	if (lst.size() == 2) {
		d_data->minInputCount = lst[0].toInt();
		d_data->maxInputCount = lst[1].toInt();
		/*if(d_data->minInputCount > d_data->maxInputCount) std::swap(d_data->minInputCount,d_data->maxInputCount);
		if(d_data->minInputCount <2)d_data->minInputCount = 2;
		if(d_data->maxInputCount <2)d_data->maxInputCount = 2;*/
		VipMultiInput* input = topLevelInputAt(0)->toMultiInput();
		input->setMinSize(d_data->minInputCount);
		input->setMaxSize(d_data->maxInputCount);
		input->resize(d_data->minInputCount);
		setWorkOnSameObjectType(d_data->need_same_type);
		setSameDataType(d_data->need_same_sub_type);
		setResampleEnabled(d_data->need_resampling, true);
	}
	else
		topLevelInputAt(0)->toMultiInput()->resize(1);

	// build the code that will be executed in the apply() member
	QString classname = "Thermavip" + proc_name;
	QString code =

	  "#retrieve this processing\n"
	  "try :\n"
	  " pr = procs[" +
	  id +
	  "]\n"
	  "except :\n"
	  " pr = procs[" +
	  id + "] = " + classname +
	  "()\n"
	  //"if init :\n"
	  //" this = pr._reset(this, time)\n"
	  //"else :\n"
	  "this = pr._apply(this, time)\n"
	  "\n"
	  "if input_count == 1:\n"
	  "  units[0] = pr.unit(0,units[0])\n"
	  "  units[1] = pr.unit(1,units[1])\n"
	  "  units[2] = pr.unit(2,units[2])\n"
	  "else:\n"
	  "  units[0] = pr.unit(0,units[0:input_count])\n"
	  "  units[1] = pr.unit(1,units[input_count:input_count*2])\n"
	  "  units[2] = pr.unit(2,units[input_count*2:input_count*3])\n"
	  "\n"
	  "if input_count > 1:\n"
	  "  name = pr.name(names)\n";

	propertyAt(1)->setData(code);
	d_data->initialize = proc_name;
	d_data->std_proc_name = proc_name;
	d_data->extractParameters.clear();
	return true;
}

QString VipPyProcessing::stdPyProcessingFile() const
{
	return d_data->std_proc_name;
}

void VipPyProcessing::resetProcessing() {}

static QVariant formatVariant(const QVariant& v)
{
	if (v.userType() != qMetaTypeId<VipPointVector>())
		return v;

	const VipPointVector vec = v.value<VipPointVector>();
	if (vec.isEmpty())
		return vipToVariant(VipNDArray());

	VipNDArrayType<double> ret(vipVector(2, vec.size()));
	double* p = ret.ptr();
	for (qsizetype i = 0; i < vec.size(); ++i) {
		p[i] = vec[i].x();
		p[i + vec.size()] = vec[i].y();
	}
	return vipToVariant(ret);
}

void VipPyProcessing::mergeData(int, int)
{
	// The code below is a property, and properties come back from session files.
	// One session is opened at every start without asking, so running it would
	// mean running whatever that file chose.
	if (!vipCanRunRestoredPythonCode(this)) {
		setError("Python code restored from a session file was not run");
		return;
	}

	VipPyCommandList cmds;

	// initialize the standard processing (if any) based on 'ThermavipPyProcessing' class
	if (d_data->initialize.toString().size() && d_data->std_proc_name != d_data->initialize.toString()) {
		setStdPyProcessingFile(d_data->initialize.toString());
	}

	bool isStdProcessing = !d_data->std_proc_name.isEmpty();

	if (isStdProcessing) {
		// Resend the Python processing class parameters if:
		// - One of the parameter is a dynamic VipOtherPlayerData
		// - One of the parameter is a VipOtherPlayerData that needs resizing
		// - The current code is different that the last one executed
		bool reset_parameters = (d_data->lastExecutedCode.isEmpty() || d_data->lastExecutedCode != propertyAt(1)->value<QString>());
		if (!reset_parameters) {
			for (QVariantMap::iterator it = d_data->stdProcessingParameters.begin(); it != d_data->stdProcessingParameters.end(); ++it) {
				if (it.value().userType() == qMetaTypeId<VipOtherPlayerData>()) {
					if (it.value().value<VipOtherPlayerData>().isDynamic()) {
						reset_parameters = true;
						break;
					}
					else if (it.value().value<VipOtherPlayerData>().shouldResizeArray()) {
						reset_parameters = true;
						break;
					}
				}
			}
		}

		if (reset_parameters) {
			// reset the parameters
			setStdProcessingParameters(d_data->stdProcessingParameters, inputs()[0].value<VipNDArray>(), &cmds);
		}
	}

	const QVector<VipAnyData> in = inputs();
	if (in.isEmpty()) {
		setError("no valid input", WrongInputNumber);
		return;
	}

	VipAnyData out = create(in.first().data());

	// get the current data units and names
	QStringList units;
	QStringList names;
	VipAnyData attrs;
	for (int i = 0; i < in.size(); ++i) {
		units << in[i].xUnit() << in[i].yUnit() << in[i].zUnit();
		names << in[i].name();
		attrs.mergeAttributes(in[i].attributes());
	}

	// find output player
	// QList<VipAbstractPlayer*> players = VipAbstractPlayer::findOutputPlayers(this);
	// int player = players.size() ? VipUniqueId::id(VipBaseDragWidget::fromChild(players.first())) : 0;

	cmds << vipCSendObject("units", units);
	cmds << vipCSendObject("names", names);
	cmds << vipCSendObject("time", out.time());
	// cmds << vipCSendObject("player", player);
	cmds << vipCSendObject("input_count", in.size());
	cmds << vipCSendObject("stylesheet", QString());
	cmds << vipCSendObject("name", names.first());
	cmds << vipCSendObject("attributes", attrs.attributes());

	if (in.size() == 1)
		cmds << vipCSendObject("this", isStdProcessing ? formatVariant(in[0].data()) : in[0].data());
	else {
		QVariantList lst;
		for (int i = 0; i < in.size(); ++i)
			lst.append(isStdProcessing ? formatVariant(in[i].data()) : in[i].data());
		cmds << vipCSendObject("this", lst);
	}

	// execute actual processing code
	QString code = propertyAt(1)->data().value<QString>();
	cmds << vipCExecCode(code, "code");
	
	QVariant res = VipPyInterpreter::instance()->sendCommands(cmds).value(d_data->maxExecutionTime);
	d_data->lastError = res.value<VipPyError>();
	if (!d_data->lastError.isNull()) {
		vip_debug("err: %s\n", d_data->lastError.traceback.toLatin1().data());
		setError(d_data->lastError.traceback);
		if (in.size() == 1)
			outputAt(0)->setData(out);
		return;
	}

	cmds.clear();
	cmds << vipCRetrieveObject("this");
	cmds << vipCRetrieveObject("units");
	cmds << vipCRetrieveObject("stylesheet");
	cmds << vipCRetrieveObject("name");
	cmds << vipCRetrieveObject("attributes");
	VipPyInterpreter::instance()->sendCommands(cmds).value(d_data->maxExecutionTime);

	QVariantMap map = res.value<QVariantMap>();
	QVariant value = map["this"];

	//TEST
	//int type = value.userType();

	// output conversion
	// specific cases: VipNDArray to VipPointVector and VipNDArray to VipComplexPointVector
	bool input_is_vector = (in[0].data().userType() == qMetaTypeId<VipPointVector>() || in[0].data().userType() == qMetaTypeId<VipComplexPointVector>());
	if (input_is_vector && value.userType() == qMetaTypeId<VipNDArray>()) {
		const VipNDArray ar = value.value<VipNDArray>();
		if (ar.shapeCount() == 2 && ar.shape(0) == 2) {
			// convert back to VipPointVector or VipComplexPointVector
			if (ar.dataType() == qMetaTypeId<complex_d>() || ar.dataType() == qMetaTypeId<complex_f>())
				value = QVariant::fromValue(value.value<VipComplexPointVector>());
			else
				value = QVariant::fromValue(value.value<VipPointVector>());
		}
	}

	out.setData(value);
	QVariantMap attributes = map["attributes"].value<QVariantMap>();
	out.mergeAttributes(attributes);

	// grab the units
	value = map["units"];
	QVariantList vunits = value.value<QVariantList>();
	if (vunits.size() > 2) {
		out.setXUnit(vunits[0].toString());
		out.setYUnit(vunits[1].toString());
		out.setZUnit(vunits[2].toString());
	}

	// grab the style sheet
	QString stylesheet = map["stylesheet"].toString();
	out.setAttribute("stylesheet", stylesheet);

	// grab the name for multi inputs only
	if (in.size() > 1) {
		QString name = map["name"].toString();
		out.setName(name);
	}

	outputAt(0)->setData(out);
	d_data->lastExecutedCode = code;
}

VipArchive& operator<<(VipArchive& ar, VipPyProcessing* p)
{
	ar.content("maxExecutionTime", p->maxExecutionTime());
	ar.content("stdPyProcessingFile", p->stdPyProcessingFile());
	ar.content("stdProcessingParameters", p->stdProcessingParameters());
	return ar;
}

VipArchive& operator>>(VipArchive& ar, VipPyProcessing* p)
{
	p->setMaxExecutionTime(ar.read("maxExecutionTime").toInt());
	// The order matters and nothing enforces it: the file has to be resolved before
	// the parameters are applied.
	const QString proc_file = ar.read("stdPyProcessingFile").toString();
	if (!proc_file.isEmpty() && !p->setStdPyProcessingFile(proc_file))
		VIP_LOG_WARNING("Python processing '" + proc_file + "' is not available here; its parameters are kept but not applied");
	p->setStdProcessingParameters(ar.read("stdProcessingParameters").value<QVariantMap>());

	QVariantMap std = p->stdProcessingParameters();
	VipOtherPlayerData data;
	for (QVariantMap::iterator it = std.begin(); it != std.end(); ++it) {
		if (it.value().userType() == qMetaTypeId<VipOtherPlayerData>()) {
			data = it.value().value<VipOtherPlayerData>();
			break;
		}
	}
	return ar;
}

static int registerStreamOperators()
{
	vipRegisterArchiveStreamOperators<VipPyProcessing*>();
	return 0;
}
static int _registerStreamOperators = vipStaticInit("registerStreamOperators", registerStreamOperators);

static VipCustomIO fromPython(const VipPyObject& obj, VipProcessingIO::Type type)
{
	if (!obj)
		return {};

	VipCustomIO ret;
	ret.name = obj.getMember("name").str();
	if (ret.name.isEmpty())
		return {};
	ret.description = obj.getMember("description").str();
	ret.editor = obj.getMember("editor").str();
	ret.type = type;
	return ret;
}

static QVariant anyToPython(const VipAnyData& any, VipPyObjectPtr& proc_type)
{
	void* p = vipAnyDataToPython(any);
	if (p)
		return vipToVariant(VipPyObjectPtr(new VipPyObject(p, borrow_t{})));
	return QVariant();
}

static QObject* buildEditor(VipPyObject& proc, const QString& member = "editor_address")
{
	if (!proc)
		return nullptr;

	auto ret = proc.callMember("editor_address");
	if (!ret)
		return nullptr;
	if (VipPyError err = VipPyError(compute_error_t{}))
		return nullptr;
	auto address = (std::uintptr_t)ret.toVariant().toLongLong();
	if (!address)
		return nullptr;

	return (QObject*)address;
}

template<class Processing>
QVariant initializePyProcessing(Processing* _this, const QVariant& value)
{
	VipPyClearError clear;
	auto* d_data = _this->d_data.get();

	VipPyObjectPtr ptr;
	VipPyObject object;

	VipGILLocker lock;
	VipPyError::clear();

	// Provided Python object could be a processing type or a processing object
	if (VipPyObjectPtr obj = value.value<VipPyObjectPtr>()) {
		if (!*obj)
			return false;
		if (obj->isType()) {
			ptr = obj;
			object = ptr->callMember("__call__", {}, {});
		}
		else {
			ptr.reset(new VipPyObject(obj->type()));
			object = *obj;
		}
	}
	if (!ptr || !object) {
		vip_debug("%s\n", VipPyError(compute_error_t{}).toString().toLatin1().data());
		return false;
	}

	auto& info = d_data->info;

	info.category = ptr->getMember("category").str();
	info.description = ptr->getMember("description").str();
	info.classname = ptr->getMember("__name__").str();
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
	info.metatype = vipVariantFromQObject(_this).userType();
#else
	info.metatype = vipVariantFromQObject(_this).metaType().id();
#endif

	info.displayHint = (VipProcessingObject::DisplayHint)object.callMember("get_display_hint").toVariant().toInt();
	info.init = value;
	d_data->useEventLoop = object.getMember("use_event_loop").toVariant().toBool();
	d_data->type = ptr;
	d_data->object = object;

	if (VipPyError err = VipPyError(compute_error_t{})) {
		_this->setLastError();
		return false;
	}

	// Initialize inputs/outputs/properties

	auto inputs = ptr->getMember("_all_inputs");
	auto multi_inputs = ptr->getMember("_all_multi_inputs");
	auto properties = ptr->getMember("_all_properties");
	auto multi_properties = ptr->getMember("_all_multi_properties");
	auto outputs = ptr->getMember("_all_outputs");
	auto multi_outputs = ptr->getMember("_all_multi_outputs");

	_this->addCustomIOFromPython(inputs, d_data->inputs, VipProcessingIO::TypeInput);
	_this->addCustomIOFromPython(multi_inputs, d_data->multi_inputs, VipProcessingIO::TypeMultiInput);
	_this->addCustomIOFromPython(properties, d_data->properties, VipProcessingIO::TypeProperty);
	_this->addCustomIOFromPython(multi_properties, d_data->multi_properties, VipProcessingIO::TypeMultiProperty);
	_this->addCustomIOFromPython(outputs, d_data->outptus, VipProcessingIO::TypeOutput);
	_this->addCustomIOFromPython(multi_outputs, d_data->multi_outputs, VipProcessingIO::TypeMultiOutput);

	// Resize multi io
	for (const auto& name : d_data->multi_inputs) {
		auto io = d_data->object.callMember("get_io", QVariantList() << name);
		if (!io) {
			_this->setLastError();
			return false;
		}
		_this->topLevelInputName(name)->toMultiInput()->resize(io.length());
	}
	for (const auto& name : d_data->multi_properties) {
		auto io = d_data->object.callMember("get_io", QVariantList() << name);
		if (!io) {
			_this->setLastError();
			return false;
		}
		_this->topLevelPropertyName(name)->toMultiProperty()->resize(io.length());
	}
	for (const auto& name : d_data->multi_outputs) {
		auto io = d_data->object.callMember("get_io", QVariantList() << name);
		if (!io) {
			_this->setLastError();
			return false;
		}
		_this->topLevelOutputName(name)->toMultiOutput()->resize(io.length());
	}

	// Import properties
	for (int i = 0; i < _this->topLevelPropertyCount(); ++i) {
		auto prop = _this->topLevelPropertyAt(i);
		if (prop->type() == VipProcessingIO::TypeProperty)
			prop->toProperty()->setData(vipAnyDataFromPython(d_data->object.callMember("get_io", QVariantList() << prop->name()), _this));
		else {
			auto mprop = prop->toMultiProperty();
			auto io = d_data->object.callMember("get_io", QVariantList() << prop->name());
			if (mprop->count() != io.length()) {
				_this->setLastError();
				return false;
			}
			for (int j = 0; j < mprop->count(); ++j)
				mprop->at(j)->setData(vipAnyDataFromPython(io.at(j), _this));
		}
	}

	// Import outputs
	for (int i = 0; i < _this->topLevelOutputCount(); ++i) {
		auto out = _this->topLevelOutputAt(i);
		if (out->type() == VipProcessingIO::TypeOutput)
			out->toOutput()->setData(vipAnyDataFromPython(d_data->object.callMember("get_io", QVariantList() << out->name()), _this));
		else {
			auto mout = out->toMultiOutput();
			auto io = d_data->object.callMember("get_io", QVariantList() << out->name());
			if (mout->count() != io.length()) {
				_this->setLastError();
				return false;
			}
			for (int j = 0; j < mout->count(); ++j)
				mout->at(j)->setData(vipAnyDataFromPython(io.at(j), _this));
		}
	}

	if (auto* dev = qobject_cast<VipPyWrapperIODevice*>(_this)) {
		// For VipPyWrapperIODevice, set VipIODevice parameters
		QString p = d_data->object.getMember("path").toVariant().toString();
		dev->setPath(p);
		int mode = d_data->object.getMember("open_mode").toVariant().toInt();
		dev->setOpenMode((VipIODevice::OpenModes)mode);
		auto size = d_data->object.getMember("size").toVariant().toLongLong();
		dev->setSize(size);
		dev->computeInternalValues();
		if (mode == VipIODevice::ReadOnly)
			// The device is already opened
			add_device((uint64_t)(uintptr_t)dev->processingObject().pyObject(), dev);
	}

	return true;
}

template<class Processing>
bool applyPyProcessing(Processing* _this)
{
	VipPyClearError clear;
	auto* d_data = _this->d_data.get();

	if (!d_data->object) {
		_this->setError("VipPyWrapperProcessing: null Python object");
		return false;
	}

	VipGILLocker lock;
	VipPyError::clear();

	// Set inputs
	for (int i = 0; i < _this->topLevelInputCount(); ++i) {
		auto in = _this->topLevelInputAt(i);
		if (in->type() == VipProcessingIO::TypeInput)
			d_data->object.callMember("set_io", QVariantList() << in->name() << 0 << anyToPython(in->data(), d_data->type));
		else {
			auto min = in->toMultiInput();
			auto io = d_data->object.callMember("get_io", QVariantList() << in->name());
			if (min->count() != io.length()) {
				// Resize Python io
				io.callMember("resize", QVariantList() << min->count());
			}
			for (int j = 0; j < min->count(); ++j)
				d_data->object.callMember("set_io", QVariantList() << in->name() << j << anyToPython(min->at(j)->data(), d_data->type));
		}
	}

	if (VipPyError err = VipPyError(compute_error_t{})) {
		_this->setLastError();
		return false;
	}

	// Set properties
	for (int i = 0; i < _this->topLevelPropertyCount(); ++i) {
		auto prop = _this->topLevelPropertyAt(i);
		if (prop->type() == VipProcessingIO::TypeProperty)
			d_data->object.callMember("set_io", QVariantList() << prop->name() << 0 << anyToPython(prop->data(), d_data->type));
		else {
			auto mprop = prop->toMultiProperty();
			auto io = d_data->object.callMember("get_io", QVariantList() << prop->name());
			if (mprop->count() != io.length()) {
				// Resize Python io
				io.callMember("resize", QVariantList() << mprop->count());
			}
			for (int j = 0; j < mprop->count(); ++j)
				d_data->object.callMember("set_io", QVariantList() << prop->name() << j << anyToPython(mprop->at(j)->data(), d_data->type));
		}
	}

	if (VipPyError err = VipPyError(compute_error_t{})) {
		_this->setLastError();
		return false;
	}

	// Apply
	d_data->object.callMember("apply");
	if (VipPyError err = VipPyError(compute_error_t{})) {
		_this->setLastError();
		return false;
	}

	// Set outputs
	for (int i = 0; i < _this->topLevelOutputCount(); ++i) {
		auto out = _this->topLevelOutputAt(i);
		if (out->type() == VipProcessingIO::TypeOutput)
			out->toOutput()->setData(vipAnyDataFromPython(d_data->object.callMember("get_io", QVariantList() << out->name()), _this));
		else {
			auto mout = out->toMultiOutput();
			auto io = d_data->object.callMember("get_io", QVariantList() << out->name());
			if (mout->count() != io.length()) {
				_this->setLastError();
				return false;
			}
			for (int j = 0; j < mout->count(); ++j)
				mout->at(j)->setData(vipAnyDataFromPython(io.at(j), _this));
		}
	}

	if (VipPyError err = VipPyError(compute_error_t{})) {
		_this->setLastError();
		return false;
	}
	return true;
}

class VipPyWrapperProcessing::PrivateData
{
public:
	VipProcessingObject::Info info;
	VipPyObjectPtr type;
	VipPyObject object;

	QStringList inputs, multi_inputs, properties, multi_properties, outptus, multi_outputs;

	bool useEventLoop = false;
};

VipPyWrapperProcessing::VipPyWrapperProcessing(QObject* parent)
  : VipProcessingObject(parent)
{
	VIP_CREATE_PRIVATE_DATA();
}

VipPyWrapperProcessing::~VipPyWrapperProcessing() {}

const VipPyObject& VipPyWrapperProcessing::processingObject() const noexcept
{
	return d_data->object;
}

const VipPyObjectPtr& VipPyWrapperProcessing::processingClass() const noexcept
{
	return d_data->type;
}

VipProcessingObject::DisplayHint VipPyWrapperProcessing::displayHint() const
{
	return d_data->info.displayHint;
}

VipPyWrapperProcessing::Info VipPyWrapperProcessing::info() const
{
	if (d_data->info.metatype)
		return d_data->info;
	else
		return VipProcessingObject::info();
}

bool VipPyWrapperProcessing::useEventLoop() const
{
	return d_data->useEventLoop;
}

void VipPyWrapperProcessing::copyParameters(VipProcessingObject* dst)
{
	VipPyClearError clear;
	VipPyWrapperProcessing* _dst = qobject_cast<VipPyWrapperProcessing*>(dst);
	if (!_dst)
		return;

	if (!d_data->type || d_data->type != _dst->d_data->type)
		return;

	VipProcessingObject::copyParameters(dst);

	VipGILLocker lock;
	d_data->object.callMember("copy_parameters", QVariantList() << QVariant::fromValue(VipPyObjectPtr(new VipPyObject(_dst->d_data->object))));
}

void VipPyWrapperProcessing::addCustomIOFromPython(const VipPyObject& obj, QStringList& names, VipProcessingIO::Type type)
{
	qsizetype len = obj.length();
	for (qsizetype i = 0; i < len; ++i) {
		if (VipCustomIO io = fromPython(obj.at(i), type)) {
			if (this->addCustomIO(io)) {
				names.push_back(io.name);
			}
		}
	}
}

QObject* VipPyWrapperProcessing::editor()
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	return buildEditor(d_data->object);
}

QVariant VipPyWrapperProcessing::initializeProcessing(const QVariant& value)
{
	return initializePyProcessing(this, value);
}

void VipPyWrapperProcessing::setLastError()
{
	if (VipPyError err = VipPyError(compute_error_t{})) {
		std::ostringstream out;
		err.printDebug(out);
		setError(out.str().c_str());
	}
	else {
		setError("Unknown error");
	}
}

void VipPyWrapperProcessing::apply()
{
	applyPyProcessing(this);
}
void VipPyWrapperProcessing::resetProcessing()
{
	VipPyClearError clear;
	if (!d_data->object) {
		setError("VipPyWrapperProcessing: null Python object");
		return;
	}

	VipGILLocker lock;
	VipPyError::clear();
	d_data->object.callMember("reset");
	if (VipPyError err = VipPyError(compute_error_t{}))
		setLastError();
}




#include <mutex>
#include <map>

static std::mutex _io_devices_mutex;
static std::map<std::uint64_t,QPointer<VipPyWrapperIODevice>> _io_devices;

void add_device(uint64_t key, VipPyWrapperIODevice* d)
{
	std::scoped_lock<std::mutex> lock(_io_devices_mutex);
	_io_devices.insert({ key, d });
}
void remove_device(uint64_t key)
{
	std::scoped_lock<std::mutex> lock(_io_devices_mutex);
	auto it = _io_devices.find(key);
	if (it != _io_devices.end()) {
		_io_devices.erase(it);
	}
}
VipPyWrapperIODevice* get_device(uint64_t key)
{
	std::scoped_lock<std::mutex> lock(_io_devices_mutex);
	auto it = _io_devices.find(key);
	if (it != _io_devices.end()) {
		return it->second;
	}
	return nullptr;
}


class VipPyWrapperIODevice::PrivateData
{
public:
	VipProcessingObject::Info info;
	VipPyObjectPtr type;
	VipPyObject object;
	QPointer<QObject> widget;

	QStringList inputs, multi_inputs, properties, multi_properties, outptus, multi_outputs;

	bool useEventLoop = false;

	VipIODevice::OpenModes supported_modes = VipIODevice::NotOpen;
	QString filters;
	VipIODevice::DeviceType device_type = VipIODevice::Resource;
	VipTimeRangeList timeWindow;
};

VipPyWrapperIODevice::VipPyWrapperIODevice(QObject* parent)
  : VipIODevice(parent)
{
	VIP_CREATE_PRIVATE_DATA();
}

VipPyWrapperIODevice::~VipPyWrapperIODevice() 
{
	close();
	if (d_data->widget)
		QMetaObject::invokeMethod(d_data->widget, "close");
}

QObject* VipPyWrapperIODevice::widget()
{
	if (d_data->widget)
		return d_data->widget;

	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	auto ret = d_data->object.callMember("widget");
	if (!ret)
		return nullptr;
	if (VipPyError err = VipPyError(compute_error_t{}))
		return nullptr;
	QObject * obj = vipQObjectFromPython(ret);
	if (obj && obj->isWidgetType()) {
		d_data->widget = obj;
		connect(obj, SIGNAL(destroyed(QObject*)), this, SLOT(deleteLater()));
	}
	return obj;
}

const VipPyObject& VipPyWrapperIODevice::processingObject() const noexcept
{
	return d_data->object;
}

const VipPyObjectPtr& VipPyWrapperIODevice::processingClass() const noexcept
{
	return d_data->type;
}

VipProcessingObject::DisplayHint VipPyWrapperIODevice::displayHint() const
{
	return d_data->info.displayHint;
}

VipPyWrapperIODevice::Info VipPyWrapperIODevice::info() const
{
	if (d_data->info.metatype)
		return d_data->info;
	else
		return VipProcessingObject::info();
}

bool VipPyWrapperIODevice::useEventLoop() const
{
	return d_data->useEventLoop;
}

void VipPyWrapperIODevice::copyParameters(VipProcessingObject* dst)
{
	VipPyClearError clear;
	VipPyWrapperIODevice* _dst = qobject_cast<VipPyWrapperIODevice*>(dst);
	if (!_dst)
		return;

	if (!d_data->type || d_data->type != _dst->d_data->type)
		return;

	VipProcessingObject::copyParameters(dst);

	VipGILLocker lock;
	d_data->object.callMember("copy_parameters", QVariantList() << QVariant::fromValue(VipPyObjectPtr(new VipPyObject(_dst->d_data->object))));
}

void VipPyWrapperIODevice::addCustomIOFromPython(const VipPyObject& obj, QStringList& names, VipProcessingIO::Type type)
{
	qsizetype len = obj.length();
	for (qsizetype i = 0; i < len; ++i) {
		if (VipCustomIO io = fromPython(obj.at(i), type)) {
			if (this->addCustomIO(io)) {
				names.push_back(io.name);
			}
		}
	}
}

QObject* VipPyWrapperIODevice::editor()
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	return buildEditor(d_data->object);
}

QObject* VipPyWrapperIODevice::toolBar()
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	return buildEditor(d_data->object, "tool_bar_address");
}

QVariant VipPyWrapperIODevice::initializeProcessing(const QVariant& value)
{
	return initializePyProcessing(this, value);
}

void VipPyWrapperIODevice::setLastError()
{
	if (VipPyError err = VipPyError(compute_error_t{})) {
		std::ostringstream out;
		err.printDebug(out);
		setError(out.str().c_str());
	}
	else {
		setError("Unknown error");
	}
}

void VipPyWrapperIODevice::updateDeviceOutput(quint64 addr, const QString& name, int index)
{
	if (VipPyWrapperIODevice* d = get_device(addr))
		d->updateOutput(name, index);
}

void VipPyWrapperIODevice::updateOutput(const QString& name, int index)
{
	//TODO:
	// update output for streaming device

	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	auto* out = topLevelOutputName(name);
	if (!out)
		return setError("invalid output name");

	if (out->toOutput()) {
		if (index != 0)
			return setError("invalid output index");
		out->toOutput()->setData(vipAnyDataFromPython(d_data->object.callMember("get_io", QVariantList() << name), this));
	}
	else {
		auto* mout = out->toMultiOutput();
		if (index < 0 || index >= mout->count())
			return setError("invalid output multi index");
		auto io = d_data->object.callMember("get_io", QVariantList() << name);
		mout->at(index)->setData(vipAnyDataFromPython(io.at(index), this));
	}

}

void VipPyWrapperIODevice::apply()
{
	VipGILLocker lock;
	VipPyError::clear();
	applyPyProcessing(this);

	if (!hasError()) {

		// Retrieve size
		qint64 size = d_data->object.getMember("size").toVariant().toLongLong();
		this->setSize(size);
	}
}
void VipPyWrapperIODevice::resetProcessing()
{
	VipPyClearError clear;
	if (!d_data->object) {
		setError("VipPyWrapperIODevice: null Python object");
		return;
	}

	VipGILLocker lock;
	VipPyError::clear();
	d_data->object.callMember("reset");
	if (VipPyError err = VipPyError(compute_error_t{}))
		setLastError();
}

bool VipPyWrapperIODevice::probe(const QString& filename, const QByteArray& first_bytes) const
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	auto ret = d_data->object.callMember("probe", QVariantList() << filename << first_bytes);
	if (VipPyError err = VipPyError(compute_error_t{}))
		return false;
	return ret.toVariant().toBool();
}
VipIODevice::OpenModes VipPyWrapperIODevice::supportedModes() const
{
	return d_data->supported_modes;
}



bool VipPyWrapperIODevice::computeInternalValues()
{
	auto mode = d_data->object.getMember("supported_modes").toVariant().toInt();
	if (VipPyError err = VipPyError(compute_error_t{})) 
		return false;
	if (mode > (int)(Append | ReadOnly | WriteOnly) || mode < 0)
		return false;
	d_data->supported_modes = (VipIODevice::OpenModes)mode;
	d_data->filters = d_data->object.getMember("file_filters").toVariant().toString();
	if (VipPyError err = VipPyError(compute_error_t{}))
		return false;
	d_data->device_type = (VipIODevice::DeviceType)d_data->object.getMember("device_type").toVariant().toInt();
	if (VipPyError err = VipPyError(compute_error_t{}))
		return false;
	d_data->timeWindow.clear();
	auto ret = d_data->object.callMember("time_window");
	if (VipPyError err = VipPyError(compute_error_t{}))
		return false;
	const QVariantList lst = ret.toVariant().value<QVariantList>();
	if (lst.size() == 2 && lst[0].canConvert<qint64>() && lst[1].canConvert<qint64>()) {
		d_data->timeWindow.push_back(VipTimeRange(lst[0].toLongLong(), lst[1].toLongLong()));
		return true;
	}
	
	for (const QVariant& v : lst) {
		const auto range = v.value<QVariantList>();
		if (range.size() != 2)
			return true;
		d_data->timeWindow.push_back(VipTimeRange(range[0].toLongLong(), range[1].toLongLong()));
	}
	return true;
}


bool VipPyWrapperIODevice::setPath(const QString& path)
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	QString p = removePrefix(path);
	p.remove(d_data->info.classname + ":");

	QString current = d_data->object.getMember("path").toVariant().toString();
	if (current != p)
		// Set the path ONLY if different to not close a device already open
		d_data->object.setMember("path", VipPyObject(vipVariantToPython(p), borrow_t{}));

	if (!VipPyError(compute_error_t{})) {
		return VipIODevice::setPath(path);
	}
	VIP_LOG_ERROR(VipPyError(compute_error_t{}).toString());
	return false;
}

bool VipPyWrapperIODevice::open(VipIODevice::OpenModes mode)
{
	close();

	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	d_data->object.callMember("open", QVariantList() << (int)mode);

	if (VipPyError err = VipPyError(compute_error_t{})) {
		setLastError();
		return false;
	}

	// Set properties
	for (int i = 0; i < topLevelPropertyCount(); ++i) {
		auto prop = topLevelPropertyAt(i);
		if (prop->type() == VipProcessingIO::TypeProperty)
			d_data->object.callMember("set_io", QVariantList() << prop->name() << 0 << anyToPython(prop->data(), d_data->type));
		else {
			auto mprop = prop->toMultiProperty();
			auto io = d_data->object.callMember("get_io", QVariantList() << prop->name());
			if (mprop->count() != io.length()) {
				// Resize Python io
				io.callMember("resize", QVariantList() << mprop->count());
			}
			for (int j = 0; j < mprop->count(); ++j)
				d_data->object.callMember("set_io", QVariantList() << prop->name() << j << anyToPython(mprop->at(j)->data(), d_data->type));
		}
	}

	// Retrieve open mode
	mode = (OpenModes)d_data->object.getMember("open_mode").toVariant().toInt();
	// Retrieve size
	qint64 size = d_data->object.getMember("size").toVariant().toLongLong();

	if (VipPyError err = VipPyError(compute_error_t{})) {
		setLastError();
		return false;
	}

	// Set outputs data and potentially resize them (in case Python open() did resize them)
	for (int i = 0; i < topLevelOutputCount(); ++i) {
		auto out = topLevelOutputAt(i);
		if (out->type() == VipProcessingIO::TypeOutput)
			out->toOutput()->setData(vipAnyDataFromPython(d_data->object.callMember("get_io", QVariantList() << out->name()), this));
		else {
			auto mout = out->toMultiOutput();
			auto io = d_data->object.callMember("get_io", QVariantList() << out->name());
			if (mout->count() != io.length())
				mout->resize(io.length());

			for (int j = 0; j < mout->count(); ++j)
				mout->at(j)->setData(vipAnyDataFromPython(io.at(j), this));
		}
	}

	if (!computeInternalValues()) {
		setLastError();
		return false;
	}

	if (VipPyError err = VipPyError(compute_error_t{})) {
		setLastError();
		return false;
	}

	add_device((uint64_t)(uintptr_t)d_data->object.pyObject(), this);

	setSize(size);
	setOpenMode(mode);
	widget();
	return true;
}

VipPyWrapperIODevice::DeviceType VipPyWrapperIODevice::deviceType() const
{
	return d_data->device_type;
}

void VipPyWrapperIODevice::close()
{
	remove_device((uint64_t)(uintptr_t)d_data->object.pyObject());
	VipIODevice::close();
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	d_data->object.callMember("close");
}

QString VipPyWrapperIODevice::fileFilters() const
{
	return d_data->filters;
}

qint64 VipPyWrapperIODevice::computeNextTime(qint64 time) const
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	auto ret = d_data->object.callMember("next_time", QVariantList() << time);
	if (VipPyError err = VipPyError(compute_error_t{}))
		return VipInvalidTime;
	return ret.toVariant().toLongLong();
}

qint64 VipPyWrapperIODevice::computePreviousTime(qint64 time) const
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	auto ret = d_data->object.callMember("prev_time", QVariantList() << time);
	if (VipPyError err = VipPyError(compute_error_t{}))
		return VipInvalidTime;
	return ret.toVariant().toLongLong();
}

qint64 VipPyWrapperIODevice::computeClosestTime(qint64 time) const
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	auto ret = d_data->object.callMember("closest_time", QVariantList() << time);
	if (VipPyError err = VipPyError(compute_error_t{}))
		return VipInvalidTime;
	return ret.toVariant().toLongLong();
}

qint64 VipPyWrapperIODevice::computePosToTime(qint64 pos) const
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	auto ret = d_data->object.callMember("pos_to_time", QVariantList() << pos);
	if (VipPyError err = VipPyError(compute_error_t{}))
		return VipInvalidTime;
	return ret.toVariant().toLongLong();
}

qint64 VipPyWrapperIODevice::computeTimeToPos(qint64 time) const
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	auto ret = d_data->object.callMember("time_to_pos", QVariantList() << time);
	if (VipPyError err = VipPyError(compute_error_t{}))
		return VipInvalidPosition;
	return ret.toVariant().toLongLong();
}

VipTimeRangeList VipPyWrapperIODevice::computeTimeWindow() const
{
	return d_data->timeWindow;
}

bool VipPyWrapperIODevice::enableStreaming(bool enable)
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();
	d_data->object.callMember("set_streaming_enabled", QVariantList() << enable);
	if (VipPyError err = VipPyError(compute_error_t{}))
		return false;
	return true;
}

bool VipPyWrapperIODevice::readData(qint64 time)
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	// Set properties
	for (int i = 0; i < topLevelPropertyCount(); ++i) {
		auto prop = topLevelPropertyAt(i);
		if (prop->type() == VipProcessingIO::TypeProperty)
			d_data->object.callMember("set_io", QVariantList() << prop->name() << 0 << anyToPython(prop->data(), d_data->type));
		else {
			auto mprop = prop->toMultiProperty();
			auto io = d_data->object.callMember("get_io", QVariantList() << prop->name());
			if (mprop->count() != io.length()) {
				// Resize Python io
				io.callMember("resize", QVariantList() << mprop->count());
			}
			for (int j = 0; j < mprop->count(); ++j)
				d_data->object.callMember("set_io", QVariantList() << prop->name() << j << anyToPython(mprop->at(j)->data(), d_data->type));
		}
	}

	if (VipPyError err = VipPyError(compute_error_t{})) {
		setLastError();
		return false;
	}

	if (d_data->widget) {
		QMetaObject::invokeMethod(
		  this,
		  [this, time]() {
			  VipPyClearError clear;
			  VipGILLocker lock;
			  VipPyError::clear();
			  this->d_data->object.callMember("read", QVariantList() << time);
		  },
		  Qt::QueuedConnection);
		return true;
	}

	d_data->object.callMember("read", QVariantList() << time);

	if (VipPyError err = VipPyError(compute_error_t{})) {
		setLastError();
		return false;
	}

	// Set outputs data and potentially resize them (in case Python open() did resize them)
	for (int i = 0; i < topLevelOutputCount(); ++i) {
		auto out = topLevelOutputAt(i);
		if (out->type() == VipProcessingIO::TypeOutput)
			out->toOutput()->setData(vipAnyDataFromPython(d_data->object.callMember("get_io", QVariantList() << out->name()), this));
		else {
			auto mout = out->toMultiOutput();
			auto io = d_data->object.callMember("get_io", QVariantList() << out->name());
			if (mout->count() != io.length()) {
				// We cannot change the output count within readData()
				setLastError();
				return false;
			}

			for (int j = 0; j < mout->count(); ++j)
				mout->at(j)->setData(vipAnyDataFromPython(io.at(j), this));
		}
	}

	if (VipPyError err = VipPyError(compute_error_t{})) {
		setLastError();
		return false;
	}
	return true;
}

VipArchive& operator<<(VipArchive& arch, VipPyWrapperProcessing* p)
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	auto type = p->processingClass();
	auto classname = type->getMember("__name__").toVariant().toString();
	arch.content("Classname", classname);

	return arch;
}

VipArchive& operator>>(VipArchive& arch, VipPyWrapperProcessing* p)
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	auto classname = arch.read("Classname").toString();
	auto info = VipProcessingObject::findProcessingObject(classname);
	if (info.metatype == qMetaTypeId<VipPyWrapperProcessing*>()) {
		bool ok = p->initializeProcessing(info.init).toBool();
		if (!ok)
			return arch;
	}
	return arch;
}

VipArchive& operator<<(VipArchive& arch, VipPyWrapperIODevice* p)
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	auto type = p->processingClass();
	auto classname = type->getMember("__name__").toVariant().toString();
	arch.content("Classname", classname);

	return arch;
}

VipArchive& operator>>(VipArchive& arch, VipPyWrapperIODevice* p)
{
	VipPyClearError clear;
	VipGILLocker lock;
	VipPyError::clear();

	auto classname = arch.read("Classname").toString();
	auto info = VipProcessingObject::findProcessingObject(classname);
	if (info.metatype == qMetaTypeId<VipPyWrapperIODevice*>()) {
		bool ok = p->initializeProcessing(info.init).toBool();
		if (!ok)
			return arch;
	}
	return arch;
}

static int registerWrappersStreamOperators()
{
	vipRegisterArchiveStreamOperators<VipPyWrapperProcessing*>();
	vipRegisterArchiveStreamOperators<VipPyWrapperIODevice*>();
	return 0;
}
static int _registerWrappersStreamOperators = vipStaticInit("registerWrappersStreamOperators", registerWrappersStreamOperators);

bool vipRegisterPythonProcessingObject(const VipPyObject& proc)
{
	VipGILLocker lock;
	VipPyClearError clear;
	// static VipPyObject vip_processing_type = getVipProcessingObjectType();

	if (!proc || !proc.isType())
		return false;

	// Check for VipIODevice
	bool is_device = proc.getMember("Sequential").toVariant().toInt() == VipIODevice::Sequential;

	if (is_device) {
		VipPyWrapperIODevice inst;
		if (!inst.initializeProcessing(QVariant::fromValue(VipPyObjectPtr(new VipPyObject(proc)))).toBool())
			return false;
		VipProcessingObject::registerAdditionalInfoObject(inst.info());
	}
	else {

		VipPyWrapperProcessing inst;
		if (!inst.initializeProcessing(QVariant::fromValue(VipPyObjectPtr(new VipPyObject(proc)))).toBool())
			return false;
		VipProcessingObject::registerAdditionalInfoObject(inst.info());
	}
	return true;
}