#include "oi_db_row.h"
#include "oi_db_driver.h"
#include "oi_errno.h"
#include "oi_lock.h"
#include <span>
#include <set>
#include <stdexcept>
#include <utility>

namespace OI::Db
{
namespace
{
std::string IdentifierLabel(std::string_view sName)
{
	if (sName.empty() || sName.size() > 256)
	{
		return "<unknown>";
	}
	for (const unsigned char iByte : sName)
	{
		if (iByte < 128 && !(iByte >= 'a' && iByte <= 'z') && !(iByte >= 'A' && iByte <= 'Z') &&
		    !(iByte >= '0' && iByte <= '9') && iByte != '_' && iByte != '-' && iByte != '$')
		{
			return "<unknown>";
		}
	}
	return std::string(sName);
}
}

std::string QuerySource::Describe(std::string_view sColumn) const
{
	const auto it = mColumns.find(sColumn);
	if (it != mColumns.end())
	{
		const auto& stTable = it->second;
		const auto& sSchema = stTable.sDatabase.empty() ? sDatabase : stTable.sDatabase;
		return "database=" + IdentifierLabel(sSchema) + " table=" + IdentifierLabel(stTable.sTable);
	}
	// 缺列没有唯一来源。列出查询结果中实际出现的表，便于排查联表别名。
	std::set<std::string> vTables;
	for (const auto& [sName, stTable] : mColumns)
	{
		if (!stTable.sTable.empty())
		{
			std::string sOrigin = IdentifierLabel(stTable.sTable);
			if (!stTable.sDatabase.empty() && stTable.sDatabase != sDatabase)
			{
				sOrigin = IdentifierLabel(stTable.sDatabase) + "." + sOrigin;
			}
			vTables.insert(std::move(sOrigin));
		}
	}
	std::string sTables;
	for (const auto& sName : vTables)
	{
		if (!sTables.empty())
		{
			sTables += ",";
		}
		sTables += sName;
	}
	if (sTables.empty())
	{
		sTables = "<unknown>";
	}
	return "database=" + IdentifierLabel(sDatabase) + " table=" + sTables;
}

RowDecodeError::RowDecodeError(const QuerySource* pSource, std::string_view sColumn, const char* pReason)
    : SqlError(OI_ERR_DECODE, (pSource ? pSource->Describe(sColumn) : "database=<unknown> table=<unknown>") + " column=" + IdentifierLabel(sColumn) + " " + pReason)
{
}

std::optional<Cell> Row::find(std::string_view sColumn) const&
{
	const auto it = mCells.find(sColumn);
	if (it == mCells.end())
	{
		return std::nullopt;
	}
	return Cell(pSource.get(), it->first, it->second);
}

Cell Row::at(std::string_view sColumn) const&
{
	const auto stCell = find(sColumn);
	if (!stCell)
	{
		throw RowDecodeError(pSource.get(), sColumn, "missing");
	}
	return *stCell;
}

bool Cell::is_null() const
{
	return !m_stValue.has_value();
}

bool Cell::is_string() const
{
	return m_stValue.has_value();
}

const std::string& Cell::as_string() const
{
	if (!m_stValue)
	{
		throw RowDecodeError(m_pSource, m_sColumn, "is NULL");
	}
	return *m_stValue;
}

template <typename T>
T Cell::Number(const char* pExpected) const
{
	T stValue{};
	if (!DecodeDbValue(as_string(), stValue))
	{
		throw RowDecodeError(m_pSource, m_sColumn, pExpected);
	}
	return stValue;
}

template <typename T>
bool Cell::CanReadNumber() const
{
	T stValue{};
	return m_stValue && DecodeDbValue(*m_stValue, stValue);
}

bool Cell::is_bool() const
{
	return CanReadNumber<bool>();
}

bool Cell::as_bool() const
{
	return Number<bool>("invalid bool");
}

bool Cell::is_int8() const
{
	return CanReadNumber<int8_t>();
}

int8_t Cell::as_int8() const
{
	return Number<int8_t>("invalid int8");
}

bool Cell::is_uint8() const
{
	return CanReadNumber<uint8_t>();
}

uint8_t Cell::as_uint8() const
{
	return Number<uint8_t>("invalid uint8");
}

bool Cell::is_int16() const
{
	return CanReadNumber<int16_t>();
}

int16_t Cell::as_int16() const
{
	return Number<int16_t>("invalid int16");
}

bool Cell::is_uint16() const
{
	return CanReadNumber<uint16_t>();
}

uint16_t Cell::as_uint16() const
{
	return Number<uint16_t>("invalid uint16");
}

bool Cell::is_int32() const
{
	return CanReadNumber<int32_t>();
}

int32_t Cell::as_int32() const
{
	return Number<int32_t>("invalid int32");
}

bool Cell::is_uint32() const
{
	return CanReadNumber<uint32_t>();
}

uint32_t Cell::as_uint32() const
{
	return Number<uint32_t>("invalid uint32");
}

bool Cell::is_int64() const
{
	return CanReadNumber<int64_t>();
}

int64_t Cell::as_int64() const
{
	return Number<int64_t>("invalid int64");
}

bool Cell::is_uint64() const
{
	return CanReadNumber<uint64_t>();
}

uint64_t Cell::as_uint64() const
{
	return Number<uint64_t>("invalid uint64");
}

bool Cell::is_float() const
{
	return CanReadNumber<float>();
}

float Cell::as_float() const
{
	return Number<float>("invalid float");
}

bool Cell::is_double() const
{
	return CanReadNumber<double>();
}

double Cell::as_double() const
{
	return Number<double>("invalid double");
}

void Error::ThrowIfFailed(int32_t iCode) const
{
	if (iCode == OI_OK)
	{
		return;
	}
	std::string sDescription = "database=" + IdentifierLabel(sDatabase) + " stage=" + IdentifierLabel(sStage) + " native=" + std::to_string(iNativeCode) + " sqlstate=" + IdentifierLabel(sSqlState);
	if (sStage == "decode_row" || sStage == "affected_rows")
	{
		sDescription += " " + sMessage;
	}
	if (iRowIndex)
	{
		sDescription += " row_index=" + std::to_string(*iRowIndex);
	}
	if (stCleanup.bFailed)
	{
		sDescription += " cleanup=" + IdentifierLabel(stCleanup.sStage) + " native=" + std::to_string(stCleanup.iNativeCode);
	}
	throw SqlError(iCode, sDescription);
}

Batch::Batch() = default;
Batch::~Batch() = default;
Batch::Batch(Batch&&) noexcept = default;
Batch& Batch::operator=(Batch&&) noexcept = default;
Batch::Batch(const Batch&) = default;
Batch& Batch::operator=(const Batch&) = default;

void Batch::Add(BoundSql stSql)
{
	m_vCommands.push_back(std::move(stSql));
}

void Batch::Add(std::string sSql, std::vector<Parameter> vParameters)
{
	m_vCommands.push_back({std::move(sSql), std::move(vParameters)});
}

void Batch::AddExpectAffected(uint64_t iExpected, std::string sSql, std::vector<Parameter> vParameters)
{
	m_vCommands.push_back({std::move(sSql), std::move(vParameters), iExpected});
}

struct Client::State
{
	OI::Thread::NativeMutex stMutex;
	std::shared_ptr<Driver> pDriver;
	std::vector<std::unique_ptr<Connection>> vIdle;
	size_t iLimit;
	size_t iCount = 0;
	OI::Thread::BlockingType iType;
	bool bClosed = false;

	State(std::shared_ptr<Driver> pDriverLocal, size_t iLimitLocal, OI::Thread::BlockingType iTypeLocal)
	    : pDriver(std::move(pDriverLocal)), iLimit(iLimitLocal), iType(iTypeLocal)
	{
	}
	~State()
	{
		if (vIdle.empty())
		{
			return;
		}
		try
		{
			auto pConnections = std::make_shared<std::vector<std::unique_ptr<Connection>>>();
			pConnections->swap(vIdle);
			const int32_t iStatus = OI::Thread::SubmitBlockingWork(iType, [pConnections, pDriverLocal = pDriver]()
			{
				(void)pDriverLocal;
				pConnections->clear();
			});
			if (iStatus != OI_OK)
			{
				pConnections->clear();
			}
		}
		catch (...)
		{
			// A failed allocation or submission leaves cleanup on this thread.
		}
	}

	void StopAccepting()
	{
		OI::Thread::NativeMutexGuard stGuard(stMutex);
		bClosed = true;
	}

	int32_t CloseIdle()
	{
		std::vector<std::unique_ptr<Connection>> vConnections;
		{
			OI::Thread::NativeMutexGuard stGuard(stMutex);
			vConnections.swap(vIdle);
			iCount -= vConnections.size();
		}
		vConnections.clear();
		return OI_OK;
	}

	int32_t Acquire(std::unique_ptr<Connection>& pConnection, Error& stError)
	{
		{
			OI::Thread::NativeMutexGuard stGuard(stMutex);
			if (bClosed || (iCount >= iLimit && vIdle.empty()))
			{
				stError.sStage = "pool";
				stError.sMessage = bClosed ? "connection pool closed" : "connection pool full";
				return bClosed ? OI_ERR_CONNECT : OI_ERR_BUSY;
			}
			if (!vIdle.empty())
			{
				pConnection = std::move(vIdle.back());
				vIdle.pop_back();
				return OI_OK;
			}
			++iCount;
		}
		try
		{
			pConnection = pDriver->Connect(stError);
		}
		catch (...)
		{
			OI::Thread::NativeMutexGuard stGuard(stMutex);
			--iCount;
			throw;
		}
		if (!pConnection)
		{
			OI::Thread::NativeMutexGuard stGuard(stMutex);
			--iCount;
			return OI_ERR_CONNECT;
		}
		return OI_OK;
	}

	void Release(std::unique_ptr<Connection> pConnection, bool bReusable, Error& stError) noexcept
	{
		if (!pConnection)
		{
			return;
		}
		try
		{
			if (bReusable && pConnection->Healthy())
			{
				Error stReset;
				if (pConnection->Reset(stReset))
				{
					OI::Thread::NativeMutexGuard stGuard(stMutex);
					if (!bClosed)
					{
						vIdle.push_back(std::move(pConnection));
						return;
					}
				}
				else
				{
					stError.stCleanup = {true, false, std::move(stReset.sStage), stReset.iNativeCode,
					    std::move(stReset.sSqlState), std::move(stReset.sMessage)};
				}
			}
		}
		catch (...)
		{
			stError.stCleanup.bFailed = true;
			stError.stCleanup.bException = true;
		}
		OI::Thread::NativeMutexGuard stGuard(stMutex);
		--iCount;
	}

	static bool Rollback(Connection& stConnection, Error& stError) noexcept
	{
		try
		{
			Error stRollback;
			if (stConnection.ExecuteControl("ROLLBACK", stRollback) == OI_OK)
			{
				return true;
			}
			stError.stCleanup = {true, false, "rollback", stRollback.iNativeCode,
			    std::move(stRollback.sSqlState), std::move(stRollback.sMessage)};
		}
		catch (...)
		{
			stError.stCleanup.bFailed = true;
			stError.stCleanup.bException = true;
		}
		return false;
	}

	static int32_t Execute(Connection& stConnection, std::span<const BoundSql> vStatements, std::vector<Result>& vResults, Error& stError)
	{
		for (const auto& stBoundSql : vStatements)
		{
			Result stResult;
			int32_t iStatus = stConnection.Execute(stBoundSql, stResult, stError);
			if (iStatus == OI_OK && stBoundSql.stExpectedAffected && stResult.iAffected != *stBoundSql.stExpectedAffected)
			{
				stError.sStage = "affected_rows";
				stError.sMessage = "statement=" + std::to_string(vResults.size() + 1) + " expected=" + std::to_string(*stBoundSql.stExpectedAffected) +
				                   " actual=" + std::to_string(stResult.iAffected);
				iStatus = OI_ERR_DB_AFFECTED_ROWS;
			}
			if (iStatus != OI_OK)
			{
				return iStatus;
			}
			vResults.push_back(std::move(stResult));
		}
		return OI_OK;
	}

	int32_t Run(std::span<const BoundSql> vStatements, bool bTransaction, std::vector<Result>& vResults, Error& stError)
	{
		std::unique_ptr<Connection> pConnection;
		int32_t iCode = Acquire(pConnection, stError);
		if (iCode != OI_OK)
		{
			return iCode;
		}
		bool bActive = false;
		bool bReusable = false;
		try
		{
			if (bTransaction)
			{
				iCode = pConnection->ExecuteControl("BEGIN", stError);
				bActive = iCode == OI_OK;
			}
			if (iCode == OI_OK)
			{
				iCode = Execute(*pConnection, vStatements, vResults, stError);
				bReusable = true;
				if (bActive && iCode == OI_OK)
				{
					iCode = pConnection->ExecuteControl("COMMIT", stError);
					bReusable = iCode == OI_OK;
				}
				if (bActive && iCode != OI_OK)
				{
					bReusable = Rollback(*pConnection, stError) && bReusable;
				}
			}
		}
		catch (...)
		{
			if (bActive)
			{
				Rollback(*pConnection, stError);
			}
			Release(std::move(pConnection), false, stError);
			throw;
		}
		Release(std::move(pConnection), bReusable, stError);
		return iCode;
	}
};

struct Client::TransactionState
{
	enum class Operation
	{
		Begin,
		Execute,
		Commit,
		Rollback
	};
	std::shared_ptr<State> pPool;
	std::unique_ptr<Connection> pConnection;
	std::atomic_bool bBusy = false;
	std::atomic_bool bFinished = false;
	std::atomic_bool bAbandoned = false;
	// Published by bFinished when a statement closes the transaction before the callback returns.
	int32_t iStatementCode = OI_OK;
	uint32_t iStatementNative = 0;
	bool bCleanupFailed = false;
	bool bCleanupException = false;
	uint32_t iCleanupNative = 0;

	void RecordFailure(int32_t iCode, const Error& stError)
	{
		iStatementCode = iCode;
		iStatementNative = stError.iNativeCode;
		bCleanupFailed = stError.stCleanup.bFailed;
		bCleanupException = stError.stCleanup.bException;
		iCleanupNative = stError.stCleanup.iNativeCode;
	}

	static void LogFailure(const char* pPhase, int32_t iCode, const Error& stError, bool bException, int32_t iRollback = OI_OK) noexcept
	{
		// A failing log sink must not replace the transaction result or terminate destruction.
		try
		{
			const auto& stCleanup = stError.stCleanup;
			LOG_ERROR("transaction phase=%s code=%d native=%u exception=%d cleanup_failed=%d cleanup_native=%u cleanup_exception=%d rollback_code=%d",
			    pPhase, iCode, stError.iNativeCode, bException, stCleanup.bFailed, stCleanup.iNativeCode, stCleanup.bException, iRollback);
		}
		catch (...)
		{
		}
	}

	explicit TransactionState(std::shared_ptr<State> pPoolLocal)
	    : pPool(std::move(pPoolLocal))
	{
	}
	~TransactionState()
	{
		if (pConnection)
		{
			Error stError;
			const bool bReusable = State::Rollback(*pConnection, stError);
			pPool->Release(std::move(pConnection), bReusable, stError);
			if (stError.stCleanup.bFailed)
			{
				LogFailure("abandoned", OI_ERR_FAIL, stError, false);
			}
		}
	}
	static void Destroy(TransactionState* pState) noexcept
	{
		if (pState->pConnection)
		{
			try
			{
				const auto iType = pState->pPool->iType;
				if (OI::Thread::SubmitBlockingWork(iType, [pState]()
				{
					delete pState;
				}) == OI_OK)
				{
					return;
				}
			}
			catch (...)
			{
			}
		}
		delete pState;
	}

	int32_t Run(Operation iOperation, std::span<const BoundSql> vStatements, std::vector<Result>& vResults, Error& stError)
	{
		if (bAbandoned.load() || bFinished.load() || (iOperation != Operation::Begin && !pConnection))
		{
			stError.sStage = "transaction_closed";
			return OI_ERR_INVALID_ARGUMENT;
		}
		int32_t iCode = OI_OK;
		bool bReusable = false;
		try
		{
			switch (iOperation)
			{
			case Operation::Begin:
				iCode = pPool->Acquire(pConnection, stError);
				if (iCode == OI_OK)
				{
					iCode = pConnection->ExecuteControl("BEGIN", stError);
				}
				if (iCode == OI_OK)
				{
					return OI_OK;
				}
				break;
			case Operation::Execute:
				iCode = State::Execute(*pConnection, vStatements, vResults, stError);
				if (iCode == OI_OK)
				{
					return OI_OK;
				}
				bReusable = State::Rollback(*pConnection, stError);
				break;
			case Operation::Commit:
				iCode = pConnection->ExecuteControl("COMMIT", stError);
				bReusable = iCode == OI_OK;
				if (!bReusable)
				{
					State::Rollback(*pConnection, stError);
				}
				break;
			case Operation::Rollback:
				iCode = pConnection->ExecuteControl("ROLLBACK", stError);
				bReusable = iCode == OI_OK;
				break;
			}
		}
		catch (...)
		{
			if (pConnection && iOperation != Operation::Rollback)
			{
				State::Rollback(*pConnection, stError);
			}
			if (iOperation == Operation::Execute)
			{
				RecordFailure(OI_ERR_FAIL, stError);
			}
			pPool->Release(std::move(pConnection), false, stError);
			bFinished = true;
			throw;
		}
		pPool->Release(std::move(pConnection), bReusable, stError);
		if (iOperation == Operation::Execute)
		{
			RecordFailure(iCode, stError);
		}
		bFinished = true;
		return iCode;
	}

	static OI::Coro::TaskResult<int32_t> RunManaged(Client stClient, TransactionCallback fnWork);

	static OI::Coro::TaskResult<int32_t> Dispatch(std::shared_ptr<TransactionState> pOwner, Operation iOperation, std::vector<BoundSql> vStatements,
	    Result* pResult, std::vector<Result>* pResults, Error& stError)
	{
		// A completed Task can be retained by its caller. Release ownership at
		// coroutine exit instead of retaining the connection in its parameters.
		auto pState = std::move(pOwner);
		stError = {};
		if (!pState || pState->bFinished || pState->bAbandoned)
		{
			stError.sStage = "transaction_closed";
			co_return OI_ERR_INVALID_ARGUMENT;
		}
		if (pState->bBusy.exchange(true))
		{
			stError.sStage = "transaction_busy";
			co_return OI_ERR_BUSY;
		}
		struct OperationGuard
		{
			TransactionState& stState;
			~OperationGuard()
			{
				stState.bBusy = false;
			}
		} stGuard{*pState};
		std::vector<Result> vResults;
		const int32_t iCode = co_await OI::Coro::RunBlocking(pState->pPool->iType, &TransactionState::Run, *pState, iOperation, std::move(vStatements), vResults, stError);
		if (iCode == OI_OK)
		{
			if (pResult)
			{
				*pResult = std::move(vResults.front());
			}
			if (pResults)
			{
				*pResults = std::move(vResults);
			}
		}
		else if (iOperation == Operation::Begin)
		{
			pState->bFinished = true;
		}
		co_return iCode;
	}
};

OI::Coro::TaskResult<int32_t> Client::ExecuteTransaction(TransactionCallback fnWork) const
{
	return TransactionState::RunManaged(*this, std::move(fnWork));
}

OI::Coro::TaskResult<int32_t> Client::TransactionState::RunManaged(Client stClient, TransactionCallback fnWork)
{
	if (!fnWork)
	{
		LogFailure("empty_callback", OI_ERR_INVALID_ARGUMENT, {}, false);
		co_return OI_ERR_INVALID_ARGUMENT;
	}
	OI::Db::Transaction stTx;
	Error stError;
	int32_t iCode = OI_ERR_FAIL;
	const char* pPhase = "begin";
	bool bException = false;
	try
	{
		iCode = co_await stClient.BeginTransaction(stTx, stError);
		if (iCode == OI_OK)
		{
			pPhase = "callback";
			iCode = co_await fnWork(stTx.Context());
			if (iCode == OI_OK && !stTx.m_pOwner->bFinished)
			{
				pPhase = "commit";
				iCode = co_await stTx.Commit(stError);
			}
		}
	}
	catch (const SqlError& stException)
	{
		bException = true;
		iCode = stException.iCode == OI_OK ? OI_ERR_FAIL : stException.iCode;
	}
	catch (...)
	{
		bException = true;
		iCode = OI_ERR_FAIL;
	}

	const auto& pOwner = stTx.m_pOwner;
	if (pOwner && pOwner->bFinished && pOwner->iStatementCode != OI_OK)
	{
		// The driver already attempted rollback. Never commit an ignored statement failure.
		pPhase = "execute";
		if (iCode == OI_OK)
		{
			iCode = pOwner->iStatementCode;
		}
		stError.iNativeCode = pOwner->iStatementNative;
		stError.stCleanup.bFailed = pOwner->bCleanupFailed;
		stError.stCleanup.bException = pOwner->bCleanupException;
		stError.stCleanup.iNativeCode = pOwner->iCleanupNative;
	}
	int32_t iRollback = OI_OK;
	if (iCode != OI_OK && pOwner && !pOwner->bFinished)
	{
		Error stRollback;
		try
		{
			iRollback = co_await stTx.Rollback(stRollback);
		}
		catch (...)
		{
			iRollback = OI_ERR_FAIL;
			stRollback.stCleanup.bException = true;
		}
		stError.stCleanup = std::move(stRollback.stCleanup);
		if (iRollback != OI_OK)
		{
			stError.stCleanup.bFailed = true;
			stError.stCleanup.iNativeCode = stRollback.iNativeCode;
		}
	}
	if (iCode != OI_OK || stError.stCleanup.bFailed)
	{
		LogFailure(pPhase, iCode, stError, bException, iRollback);
	}
	co_return iCode;
}

bool Client::SameContext(const Client& stOther) const noexcept
{
	return m_pState == stOther.m_pState && !m_pTransaction.owner_before(stOther.m_pTransaction) && !stOther.m_pTransaction.owner_before(m_pTransaction);
}

bool Client::HasTransactionContext() const noexcept
{
	const std::weak_ptr<TransactionState> pEmpty;
	return pEmpty.owner_before(m_pTransaction) || m_pTransaction.owner_before(pEmpty);
}

OI::Coro::TaskResult<int32_t> Client::BeginTransaction(OI::Db::Transaction& stTransaction, Error& stError) const
{
	if (!m_pState || (stTransaction.m_pOwner && !stTransaction.m_pOwner->bFinished))
	{
		return BuildStatus(OI_ERR_INVALID_ARGUMENT, stError);
	}
	auto pState = std::shared_ptr<TransactionState>(new TransactionState(m_pState), TransactionState::Destroy);
	stTransaction.m_pOwner = pState;
	return TransactionState::Dispatch(std::move(pState), TransactionState::Operation::Begin, {}, nullptr, nullptr, stError);
}

Transaction::~Transaction()
{
	if (m_pOwner)
	{
		m_pOwner->bAbandoned = true;
	}
}

OI::Coro::TaskResult<int32_t> Transaction::Commit(Error& stError)
{
	return Client::TransactionState::Dispatch(m_pOwner, Client::TransactionState::Operation::Commit, {}, nullptr, nullptr, stError);
}

OI::Coro::TaskResult<int32_t> Transaction::Rollback(Error& stError)
{
	return Client::TransactionState::Dispatch(m_pOwner, Client::TransactionState::Operation::Rollback, {}, nullptr, nullptr, stError);
}

Client::Client(std::shared_ptr<Driver> pDriver, size_t iConnectionLimit, OI::Thread::BlockingType iType)
{
	if (!pDriver || iConnectionLimit == 0)
	{
		throw std::invalid_argument("database driver and positive connection limit are required");
	}
	OI::Thread::InitializeBlockingPools();
	m_pState = std::make_shared<State>(std::move(pDriver), iConnectionLimit, iType);
}

OI::Coro::TaskResult<int32_t> Client::Close() const
{
	auto pState = m_pState;
	if (!pState)
	{
		if (HasTransactionContext())
		{
			return ReadyStatus(OI_ERR_INVALID_ARGUMENT);
		}
		return ReadyStatus(OI_OK);
	}
	pState->StopAccepting();
	return OI::Coro::RunBlocking(pState->iType, [pState]() -> int32_t
	{
		return pState->CloseIdle();
	});
}

OI::Coro::TaskResult<int32_t> Client::Call(std::string sSql, std::vector<Parameter> vParameters, Result& stResult, Error& stError) const
{
	return CallStatement({std::move(sSql), std::move(vParameters)}, stResult, stError);
}

OI::Coro::TaskResult<int32_t> Client::CallStatement(BoundSql stSql, Result& stResult, Error& stError) const
{
	auto pState = m_pState;
	if (!pState)
	{
		if (!HasTransactionContext())
		{
			return BuildStatus(OI_ERR_INVALID_ARGUMENT, stError);
		}
		std::vector<BoundSql> vStatements;
		vStatements.push_back(std::move(stSql));
		return TransactionState::Dispatch(m_pTransaction.lock(), TransactionState::Operation::Execute, std::move(vStatements), &stResult, nullptr, stError);
	}
	stError = {};
	return OI::Coro::RunBlocking(pState->iType, [pState, stBoundSql = std::move(stSql), pResult = &stResult, pError = &stError]() -> int32_t
	{
		std::vector<Result> vResults;
		const int32_t iStatus = pState->Run(std::span(&stBoundSql, 1), false, vResults, *pError);
		if (iStatus == OI_OK)
		{
			*pResult = std::move(vResults.front());
		}
		return iStatus;
	});
}

OI::Coro::TaskResult<int32_t> Client::Transaction(Batch stBatch, std::vector<Result>& vResults, Error& stError) const
{
	auto pState = m_pState;
	if (!pState)
	{
		if (!HasTransactionContext())
		{
			return BuildStatus(OI_ERR_INVALID_ARGUMENT, stError);
		}
		return TransactionState::Dispatch(m_pTransaction.lock(), TransactionState::Operation::Execute, std::move(stBatch.m_vCommands), nullptr, &vResults, stError);
	}
	stError = {};
	return OI::Coro::RunBlocking(pState->iType, [pState, vStatements = std::move(stBatch.m_vCommands), pResults = &vResults, pError = &stError]() -> int32_t
	{
		std::vector<Result> vLocalResults;
		const int32_t iStatus = pState->Run(vStatements, true, vLocalResults, *pError);
		if (iStatus == OI_OK)
		{
			*pResults = std::move(vLocalResults);
		}
		return iStatus;
	});
}

OI::Coro::TaskResult<int32_t> Client::BuildStatus(int32_t iCode, Error& stError)
{
	stError = {};
	if (iCode != OI_OK)
	{
		stError.sStage = "build_statement";
	}
	return ReadyStatus(iCode);
}

OI::Coro::TaskResult<int32_t> Client::ReadyStatus(int32_t iCode)
{
	co_return iCode;
}

OI::Coro::TaskResult<int32_t> Client::ExecuteWrite(Client stClient, BoundSql stBoundSql, Error& stError)
{
	Result stResult;
	co_return co_await stClient.CallStatement(std::move(stBoundSql), stResult, stError);
}

OI::Coro::TaskResult<int32_t> Client::ExecuteTableBatch(Client stClient, Batch stBatch, Error& stError)
{
	std::vector<Result> vResults;
	co_return co_await stClient.Transaction(std::move(stBatch), vResults, stError);
}
}
