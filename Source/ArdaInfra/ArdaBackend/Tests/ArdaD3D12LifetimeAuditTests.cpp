#include "ArdaTestBackend.h"
#include "ArdaTestRhiHelpers.h"
#include "RHI/Interop/ArdaExternalInterop.h"
#include <gtest/gtest.h>

#if defined(ARDA_TEST_NATIVE_D3D12)
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cstring>
#include <thread>
#include <vector>
#include "RHI/Device/ArdaRHIDiagnostics.h"

namespace
{
	using namespace arda;
	using namespace arda::test_helpers;
	using Microsoft::WRL::ComPtr;

	template <class TDerived, class TInterface>
	class TArdaD3D12ComBase : public TInterface
	{
	public:
		ULONG STDMETHODCALLTYPE AddRef() override
		{
			return ++mReferences;
		}

		ULONG STDMETHODCALLTYPE Release() override
		{
			const ULONG Remaining = --mReferences;
			if (!Remaining)
			{
				delete static_cast<TDerived*>(this);
			}
			return Remaining;
		}

	protected:
		std::atomic<ULONG> mReferences{1};
	};

	template <class TDerived, class TInterface>
	class TArdaD3D12ObjectProxy : public TArdaD3D12ComBase<TDerived, TInterface>
	{
	public:
		explicit TArdaD3D12ObjectProxy(TInterface* Native)
		    : mNative(Native)
		{
		}

		HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID G, UINT* S, void* D) override
		{
			return mNative->GetPrivateData(G, S, D);
		}

		HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID G, UINT S, const void* D) override
		{
			return mNative->SetPrivateData(G, S, D);
		}

		HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID G, const IUnknown* D) override
		{
			return mNative->SetPrivateDataInterface(G, D);
		}

		HRESULT STDMETHODCALLTYPE SetName(LPCWSTR N) override
		{
			return mNative->SetName(N);
		}

	protected:
		ComPtr<TInterface> mNative;
	};

#define ARDA_D3D12_FWD(Ret, Name, Params, Args)                                                                        \
	Ret STDMETHODCALLTYPE Name Params override                                                                         \
	{                                                                                                                  \
		return mNative->Name Args;                                                                                     \
	}

	class FArdaD3D12AuditDred final : public TArdaD3D12ComBase<FArdaD3D12AuditDred, ID3D12DeviceRemovedExtendedData1>
	{
	public:
		FArdaD3D12AuditDred()
		{
			std::memset(mName, 'B', sizeof(mName) - 1);
			for (size_t I = 0; I < mNodes.size(); ++I)
			{
				auto& N = mNodes[I];
				N.pCommandListDebugNameA = mName;
				N.pCommandQueueDebugNameA = "Injected queue";
				N.BreadcrumbCount = 4;
				N.pLastBreadcrumbValue = &mCompleted;
				N.pNext = I + 1 < mNodes.size() ? &mNodes[I + 1] : nullptr;
			}
			mAllocation.ObjectNameA = "Injected live buffer";
			mAllocation.AllocationType = D3D12_DRED_ALLOCATION_TYPE_RESOURCE;
		}

		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID If, void** Obj) override
		{
			if (!Obj)
			{
				return E_POINTER;
			}
			*Obj = nullptr;
			if (If != __uuidof(IUnknown) && If != __uuidof(ID3D12DeviceRemovedExtendedData) &&
			    If != __uuidof(ID3D12DeviceRemovedExtendedData1))
			{
				return E_NOINTERFACE;
			}
			*Obj = this;
			AddRef();
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE GetAutoBreadcrumbsOutput(D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT*) override
		{
			return E_NOTIMPL;
		}

		HRESULT STDMETHODCALLTYPE GetPageFaultAllocationOutput(D3D12_DRED_PAGE_FAULT_OUTPUT*) override
		{
			return E_NOTIMPL;
		}

		HRESULT STDMETHODCALLTYPE GetAutoBreadcrumbsOutput1(D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1* Out) override
		{
			Out->pHeadAutoBreadcrumbNode = mNodes.data();
			return S_OK;
		}

		HRESULT STDMETHODCALLTYPE GetPageFaultAllocationOutput1(D3D12_DRED_PAGE_FAULT_OUTPUT1* Out) override
		{
			*Out = {0xABC000, &mAllocation, nullptr};
			return S_OK;
		}

	private:
		std::array<D3D12_AUTO_BREADCRUMB_NODE1, ArdaRHIMaxDiagnosticEntries + 1> mNodes{};
		D3D12_DRED_ALLOCATION_NODE1 mAllocation{};
		UINT mCompleted = 2;
		char mName[1100]{};
	};

	class FArdaD3D12AuditDevice final : public TArdaD3D12ObjectProxy<FArdaD3D12AuditDevice, ID3D12Device>
	{
	public:
		using TArdaD3D12ObjectProxy::TArdaD3D12ObjectProxy;

		uint32_t mFailFenceCall = 0, mFenceCalls = 0, mRtvCount = 0, mDsvCount = 0;
		HRESULT mRemovedReason = S_OK;
		ComPtr<ID3D12DeviceRemovedExtendedData1> mDredOverride;
		D3D12_RENDER_TARGET_VIEW_DESC mLastRtv{};
		D3D12_DEPTH_STENCIL_VIEW_DESC mLastDsv{};

		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID If, void** Obj) override
		{
			if (!Obj)
			{
				return E_POINTER;
			}
			if (If == __uuidof(IUnknown) || If == __uuidof(ID3D12Object) || If == __uuidof(ID3D12Device))
			{
				*Obj = this;
				AddRef();
				return S_OK;
			}
			if (mDredOverride && If == __uuidof(ID3D12DeviceRemovedExtendedData1))
			{
				return mDredOverride->QueryInterface(If, Obj);
			}
			return mNative->QueryInterface(If, Obj);
		}

		void STDMETHODCALLTYPE CreateRenderTargetView(ID3D12Resource* R,
		    const D3D12_RENDER_TARGET_VIEW_DESC* D,
		    D3D12_CPU_DESCRIPTOR_HANDLE H) override
		{
			++mRtvCount;
			mLastRtv = D ? *D : D3D12_RENDER_TARGET_VIEW_DESC{};
			mNative->CreateRenderTargetView(R, D, H);
		}

		void STDMETHODCALLTYPE CreateDepthStencilView(ID3D12Resource* R,
		    const D3D12_DEPTH_STENCIL_VIEW_DESC* D,
		    D3D12_CPU_DESCRIPTOR_HANDLE H) override
		{
			++mDsvCount;
			mLastDsv = D ? *D : D3D12_DEPTH_STENCIL_VIEW_DESC{};
			mNative->CreateDepthStencilView(R, D, H);
		}

		HRESULT STDMETHODCALLTYPE CreateFence(UINT64 V, D3D12_FENCE_FLAGS F, REFIID I, void** P) override
		{
			if (++mFenceCalls == mFailFenceCall)
			{
				*P = nullptr;
				return E_OUTOFMEMORY;
			}
			return mNative->CreateFence(V, F, I, P);
		}

		HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override
		{
			return FAILED(mRemovedReason) ? mRemovedReason : mNative->GetDeviceRemovedReason();
		}

		ARDA_D3D12_FWD(UINT, GetNodeCount, (), ())
		ARDA_D3D12_FWD(HRESULT, CreateCommandQueue, (const D3D12_COMMAND_QUEUE_DESC* a, REFIID b, void** c), (a, b, c))
		ARDA_D3D12_FWD(HRESULT, CreateCommandAllocator, (D3D12_COMMAND_LIST_TYPE a, REFIID b, void** c), (a, b, c))
		ARDA_D3D12_FWD(HRESULT,
		    CreateGraphicsPipelineState,
		    (const D3D12_GRAPHICS_PIPELINE_STATE_DESC* a, REFIID b, void** c),
		    (a, b, c))
		ARDA_D3D12_FWD(HRESULT,
		    CreateComputePipelineState,
		    (const D3D12_COMPUTE_PIPELINE_STATE_DESC* a, REFIID b, void** c),
		    (a, b, c))
		ARDA_D3D12_FWD(HRESULT,
		    CreateCommandList,
		    (UINT a, D3D12_COMMAND_LIST_TYPE b, ID3D12CommandAllocator* c, ID3D12PipelineState* d, REFIID e, void** f),
		    (a, b, c, d, e, f))
		ARDA_D3D12_FWD(HRESULT, CheckFeatureSupport, (D3D12_FEATURE a, void* b, UINT c), (a, b, c))
		ARDA_D3D12_FWD(HRESULT,
		    CreateDescriptorHeap,
		    (const D3D12_DESCRIPTOR_HEAP_DESC* a, REFIID b, void** c),
		    (a, b, c))
		ARDA_D3D12_FWD(UINT, GetDescriptorHandleIncrementSize, (D3D12_DESCRIPTOR_HEAP_TYPE a), (a))
		ARDA_D3D12_FWD(HRESULT,
		    CreateRootSignature,
		    (UINT a, const void* b, SIZE_T c, REFIID d, void** e),
		    (a, b, c, d, e))
		ARDA_D3D12_FWD(void,
		    CreateConstantBufferView,
		    (const D3D12_CONSTANT_BUFFER_VIEW_DESC* a, D3D12_CPU_DESCRIPTOR_HANDLE b),
		    (a, b))
		ARDA_D3D12_FWD(void,
		    CreateShaderResourceView,
		    (ID3D12Resource * a, const D3D12_SHADER_RESOURCE_VIEW_DESC* b, D3D12_CPU_DESCRIPTOR_HANDLE c),
		    (a, b, c))
		ARDA_D3D12_FWD(void,
		    CreateUnorderedAccessView,
		    (ID3D12Resource * a,
		        ID3D12Resource* b,
		        const D3D12_UNORDERED_ACCESS_VIEW_DESC* c,
		        D3D12_CPU_DESCRIPTOR_HANDLE d),
		    (a, b, c, d))
		ARDA_D3D12_FWD(void, CreateSampler, (const D3D12_SAMPLER_DESC* a, D3D12_CPU_DESCRIPTOR_HANDLE b), (a, b))
		ARDA_D3D12_FWD(void,
		    CopyDescriptors,
		    (UINT a,
		        const D3D12_CPU_DESCRIPTOR_HANDLE* b,
		        const UINT* c,
		        UINT d,
		        const D3D12_CPU_DESCRIPTOR_HANDLE* e,
		        const UINT* f,
		        D3D12_DESCRIPTOR_HEAP_TYPE g),
		    (a, b, c, d, e, f, g))
		ARDA_D3D12_FWD(void,
		    CopyDescriptorsSimple,
		    (UINT a, D3D12_CPU_DESCRIPTOR_HANDLE b, D3D12_CPU_DESCRIPTOR_HANDLE c, D3D12_DESCRIPTOR_HEAP_TYPE d),
		    (a, b, c, d))
		ARDA_D3D12_FWD(D3D12_RESOURCE_ALLOCATION_INFO,
		    GetResourceAllocationInfo,
		    (UINT a, UINT b, const D3D12_RESOURCE_DESC* c),
		    (a, b, c))
		ARDA_D3D12_FWD(D3D12_HEAP_PROPERTIES, GetCustomHeapProperties, (UINT a, D3D12_HEAP_TYPE b), (a, b))
		ARDA_D3D12_FWD(HRESULT,
		    CreateCommittedResource,
		    (const D3D12_HEAP_PROPERTIES* a,
		        D3D12_HEAP_FLAGS b,
		        const D3D12_RESOURCE_DESC* c,
		        D3D12_RESOURCE_STATES d,
		        const D3D12_CLEAR_VALUE* e,
		        REFIID f,
		        void** g),
		    (a, b, c, d, e, f, g))
		ARDA_D3D12_FWD(HRESULT, CreateHeap, (const D3D12_HEAP_DESC* a, REFIID b, void** c), (a, b, c))
		ARDA_D3D12_FWD(HRESULT,
		    CreatePlacedResource,
		    (ID3D12Heap * a,
		        UINT64 b,
		        const D3D12_RESOURCE_DESC* c,
		        D3D12_RESOURCE_STATES d,
		        const D3D12_CLEAR_VALUE* e,
		        REFIID f,
		        void** g),
		    (a, b, c, d, e, f, g))
		ARDA_D3D12_FWD(HRESULT,
		    CreateReservedResource,
		    (const D3D12_RESOURCE_DESC* a, D3D12_RESOURCE_STATES b, const D3D12_CLEAR_VALUE* c, REFIID d, void** e),
		    (a, b, c, d, e))
		ARDA_D3D12_FWD(HRESULT,
		    CreateSharedHandle,
		    (ID3D12DeviceChild * a, const SECURITY_ATTRIBUTES* b, DWORD c, LPCWSTR d, HANDLE* e),
		    (a, b, c, d, e))
		ARDA_D3D12_FWD(HRESULT, OpenSharedHandle, (HANDLE a, REFIID b, void** c), (a, b, c))
		ARDA_D3D12_FWD(HRESULT, OpenSharedHandleByName, (LPCWSTR a, DWORD b, HANDLE* c), (a, b, c))
		ARDA_D3D12_FWD(HRESULT, MakeResident, (UINT a, ID3D12Pageable* const* b), (a, b))
		ARDA_D3D12_FWD(HRESULT, Evict, (UINT a, ID3D12Pageable* const* b), (a, b))
		ARDA_D3D12_FWD(void,
		    GetCopyableFootprints,
		    (const D3D12_RESOURCE_DESC* a,
		        UINT b,
		        UINT c,
		        UINT64 d,
		        D3D12_PLACED_SUBRESOURCE_FOOTPRINT* e,
		        UINT* f,
		        UINT64* g,
		        UINT64* h),
		    (a, b, c, d, e, f, g, h))
		ARDA_D3D12_FWD(HRESULT, CreateQueryHeap, (const D3D12_QUERY_HEAP_DESC* a, REFIID b, void** c), (a, b, c))
		ARDA_D3D12_FWD(HRESULT, SetStablePowerState, (BOOL a), (a))
		ARDA_D3D12_FWD(HRESULT,
		    CreateCommandSignature,
		    (const D3D12_COMMAND_SIGNATURE_DESC* a, ID3D12RootSignature* b, REFIID c, void** d),
		    (a, b, c, d))
		ARDA_D3D12_FWD(void,
		    GetResourceTiling,
		    (ID3D12Resource * a,
		        UINT* b,
		        D3D12_PACKED_MIP_INFO* c,
		        D3D12_TILE_SHAPE* d,
		        UINT* e,
		        UINT f,
		        D3D12_SUBRESOURCE_TILING* g),
		    (a, b, c, d, e, f, g))
		ARDA_D3D12_FWD(LUID, GetAdapterLuid, (), ())
	};

	class FArdaD3D12AuditQueue final : public TArdaD3D12ObjectProxy<FArdaD3D12AuditQueue, ID3D12CommandQueue>
	{
	public:
		using TArdaD3D12ObjectProxy::TArdaD3D12ObjectProxy;

		std::atomic<bool> mbFailSignal{false};
		std::atomic<uint32_t> mSignalCalls{0};

		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID If, void** Obj) override
		{
			if (!Obj)
			{
				return E_POINTER;
			}
			if (If == __uuidof(IUnknown) || If == __uuidof(ID3D12Object) || If == __uuidof(ID3D12DeviceChild) ||
			    If == __uuidof(ID3D12Pageable) || If == __uuidof(ID3D12CommandQueue))
			{
				*Obj = this;
				AddRef();
				return S_OK;
			}
			return mNative->QueryInterface(If, Obj);
		}

		HRESULT STDMETHODCALLTYPE Signal(ID3D12Fence* F, UINT64 V) override
		{
			mSignalCalls.fetch_add(1, std::memory_order_relaxed);
			return mbFailSignal.load(std::memory_order_relaxed) ? E_OUTOFMEMORY : mNative->Signal(F, V);
		}

		ARDA_D3D12_FWD(HRESULT, GetDevice, (REFIID a, void** b), (a, b))
		ARDA_D3D12_FWD(void,
		    UpdateTileMappings,
		    (ID3D12Resource * a,
		        UINT b,
		        const D3D12_TILED_RESOURCE_COORDINATE* c,
		        const D3D12_TILE_REGION_SIZE* d,
		        ID3D12Heap* e,
		        UINT f,
		        const D3D12_TILE_RANGE_FLAGS* g,
		        const UINT* h,
		        const UINT* i,
		        D3D12_TILE_MAPPING_FLAGS j),
		    (a, b, c, d, e, f, g, h, i, j))
		ARDA_D3D12_FWD(void,
		    CopyTileMappings,
		    (ID3D12Resource * a,
		        const D3D12_TILED_RESOURCE_COORDINATE* b,
		        ID3D12Resource* c,
		        const D3D12_TILED_RESOURCE_COORDINATE* d,
		        const D3D12_TILE_REGION_SIZE* e,
		        D3D12_TILE_MAPPING_FLAGS f),
		    (a, b, c, d, e, f))
		ARDA_D3D12_FWD(void, ExecuteCommandLists, (UINT a, ID3D12CommandList* const* b), (a, b))
		ARDA_D3D12_FWD(void, SetMarker, (UINT a, const void* b, UINT c), (a, b, c))
		ARDA_D3D12_FWD(void, BeginEvent, (UINT a, const void* b, UINT c), (a, b, c))
		ARDA_D3D12_FWD(void, EndEvent, (), ())
		ARDA_D3D12_FWD(HRESULT, Wait, (ID3D12Fence * a, UINT64 b), (a, b))
		ARDA_D3D12_FWD(HRESULT, GetTimestampFrequency, (UINT64 * a), (a))
		ARDA_D3D12_FWD(HRESULT, GetClockCalibration, (UINT64 * a, UINT64* b), (a, b))
		ARDA_D3D12_FWD(D3D12_COMMAND_QUEUE_DESC, GetDesc, (), ())
	};

#undef ARDA_D3D12_FWD

	struct FArdaD3D12AuditHost
	{
		ComPtr<ID3D12Device> mDevice;
		ComPtr<ID3D12CommandQueue> mQueue, mComputeQueue;
		ComPtr<ID3D12Fence> mGate;
	};

	struct FArdaD3D12AuditProvider : IArdaExternalDeviceProvider
	{
		eastl::shared_ptr<FArdaD3D12AuditHost> mHost;
		ComPtr<ID3D12Device> mDeviceOverride;
		ComPtr<ID3D12CommandQueue> mQueueOverride;
		eastl::shared_ptr<void> mLifetimeOverride;

		const char* GetBackendName() const noexcept override
		{
			return "native-d3d12";
		}

		bool GetExternalDeviceDesc(FArdaExternalDeviceDesc& Out) const override
		{
			Out = {};
			Out.mBackendName = "native-d3d12";
			Out.mNativeApi = "d3d12";
			Out.mDevice = FArdaNativeObject(mDeviceOverride ? mDeviceOverride.Get() : mHost->mDevice.Get());
			Out.mQueues = {{EArdaRHIQueueType::Graphics,
			                   FArdaNativeObject(mQueueOverride ? mQueueOverride.Get() : mHost->mQueue.Get()),
			                   0,
			                   0},
			    {EArdaRHIQueueType::Compute, FArdaNativeObject(mHost->mComputeQueue.Get()), 0, 0}};
			return true;
		}

		eastl::shared_ptr<void> GetLifetimeToken() const override
		{
			return mLifetimeOverride ? mLifetimeOverride : mHost;
		}
	};

	class FArdaD3D12LifetimeProbe final : public TArdaD3D12ComBase<FArdaD3D12LifetimeProbe, IUnknown>
	{
	public:
		explicit FArdaD3D12LifetimeProbe(eastl::shared_ptr<std::atomic<bool>> Released)
		    : mReleased(eastl::move(Released))
		{
		}

		~FArdaD3D12LifetimeProbe()
		{
			mReleased->store(true);
		}

		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID If, void** Obj) override
		{
			if (!Obj)
			{
				return E_POINTER;
			}
			*Obj = nullptr;
			if (If != __uuidof(IUnknown))
			{
				return E_NOINTERFACE;
			}
			*Obj = this;
			AddRef();
			return S_OK;
		}

	private:
		eastl::shared_ptr<std::atomic<bool>> mReleased;
	};

	HRESULT AttachHeapProbe(const FArdaRHIHeapRef& Heap,
	    const GUID& Id,
	    const eastl::shared_ptr<std::atomic<bool>>& Released)
	{
		auto* Native = static_cast<ID3D12Heap*>(const_cast<void*>(Heap->GetMemoryAllocationInfo().mIdentity));
		auto* Probe = new FArdaD3D12LifetimeProbe(Released);
		const HRESULT Hr = Native->SetPrivateDataInterface(Id, Probe);
		Probe->Release();
		return Hr;
	}

	class FArdaD3D12LifetimeAudit : public testing::Test
	{
	protected:
		FArdaD3D12AuditProvider mProvider;
		FArdaRHIDeviceRef mDevice;
		ComPtr<ID3D12InfoQueue> mDiagnostics;
		bool mbRegistered = false;

		void ReinitWithDeviceOverride(FArdaD3D12AuditDevice* Override)
		{
			ASSERT_TRUE(mDevice->WaitForIdle());
			mDevice.Reset();
			ShutdownBackend();
			mProvider.mDeviceOverride.Attach(Override);
			ARDA_REQUIRE_BACKEND();
			mDevice = GetDevice();
		}

		void SetUp() override
		{
			ShutdownBackend();
#if ARDA_TEST_ENABLE_VALIDATION
			ComPtr<ID3D12Debug> Debug;
			if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&Debug))))
			{
				GTEST_SKIP() << "D3D12 validation unavailable";
			}
			Debug->EnableDebugLayer();
#endif
			mProvider.mHost = eastl::make_shared<FArdaD3D12AuditHost>();
			auto& H = *mProvider.mHost;
			if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&H.mDevice))))
			{
				GTEST_SKIP() << "D3D12 device unavailable";
			}
			D3D12_COMMAND_QUEUE_DESC Q{};
			Q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
			ASSERT_TRUE(SUCCEEDED(H.mDevice->CreateCommandQueue(&Q, IID_PPV_ARGS(&H.mQueue))));
			Q.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
			ASSERT_TRUE(SUCCEEDED(H.mDevice->CreateCommandQueue(&Q, IID_PPV_ARGS(&H.mComputeQueue))));
			ASSERT_TRUE(SUCCEEDED(H.mDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&H.mGate))));
			(void)H.mDevice.As(&mDiagnostics);
			ASSERT_TRUE(RegisterExternalDeviceProvider(mProvider));
			mbRegistered = true;
			auto Cfg = MakeArdaTestBackendConfiguration();
			Cfg.mBackendName = "native-d3d12";
			Cfg.mDeviceSource = EArdaDeviceSource::ExternalProvider;
			Cfg.mShaderCompilationMode = EArdaShaderCompilationMode::LoadOnly;
			ASSERT_TRUE(ConfigureBackend(Cfg));
			ARDA_REQUIRE_BACKEND();
			mDevice = GetDevice();
			ASSERT_TRUE(mDevice);
		}

		void TearDown() override
		{
			if (mProvider.mHost && mProvider.mHost->mGate)
			{
				EXPECT_TRUE(SUCCEEDED(mProvider.mHost->mGate->Signal(1)));
			}
			if (mDevice)
			{
				EXPECT_TRUE(mDevice->WaitForIdle());
				mDevice.Reset();
			}
			ShutdownBackend();
			if (mbRegistered)
			{
				EXPECT_TRUE(UnregisterExternalDeviceProvider(mProvider));
			}
			EXPECT_TRUE(ConfigureBackend(MakeArdaTestBackendConfiguration()));
			if (mDiagnostics)
			{
				for (UINT64 I = 0; I < mDiagnostics->GetNumStoredMessages(); ++I)
				{
					SIZE_T Size = 0;
					ASSERT_TRUE(SUCCEEDED(mDiagnostics->GetMessage(I, nullptr, &Size)));
					std::vector<uint8_t> Bytes(Size);
					auto* Msg = reinterpret_cast<D3D12_MESSAGE*>(Bytes.data());
					ASSERT_TRUE(SUCCEEDED(mDiagnostics->GetMessage(I, Msg, &Size)));
					EXPECT_GT(Msg->Severity, D3D12_MESSAGE_SEVERITY_ERROR) << Msg->pDescription;
				}
			}
		}
	};
}

TEST_F(FArdaD3D12LifetimeAudit, ResetWhileBlockedConcurrentSubmitTrimAndFacts)
{
	// Reset while submission is blocked preserves both recordings.
	{
		const auto Desc = MakeBufferDesc(sizeof(uint32_t), EArdaRHIBufferUsage::None);
		auto First = mDevice->CreateBuffer(Desc), Second = mDevice->CreateBuffer(Desc);
		auto Cmd = mDevice->CreateCommandList();
		ASSERT_TRUE(First && Second && Cmd);
		const uint32_t V1 = 0x12345678u, V2 = 0x87654321u;
		ASSERT_TRUE(
		    Cmd.mValue->Open() && Cmd.mValue->WriteBuffer(*First.mValue, &V1, sizeof(V1)) && Cmd.mValue->Close());
		auto& Host = *mProvider.mHost;
		ASSERT_TRUE(SUCCEEDED(Host.mQueue->Wait(Host.mGate.Get(), 1)));
		auto Sub1 = mDevice->ExecuteCommandList(Cmd.mValue);
		ASSERT_TRUE(Sub1);
		auto Pend = mDevice->PollSubmission(Sub1.mValue);
		ASSERT_TRUE(Pend && !Pend.mValue);
		ASSERT_TRUE(
		    Cmd.mValue->Reset() && Cmd.mValue->WriteBuffer(*Second.mValue, &V2, sizeof(V2)) && Cmd.mValue->Close());
		auto Sub2 = mDevice->ExecuteCommandList(Cmd.mValue);
		ASSERT_TRUE(Sub2 && SUCCEEDED(Host.mGate->Signal(1)) && mDevice->WaitForSubmission(Sub2.mValue));
		auto R1 = ReadbackBuffer<uint32_t>(*mDevice, *First.mValue, 1);
		auto R2 = ReadbackBuffer<uint32_t>(*mDevice, *Second.mValue, 1);
		ASSERT_TRUE(R1 && R2);
		EXPECT_EQ(R1.mValue[0], V1);
		EXPECT_EQ(R2.mValue[0], V2);
	}

	// Concurrent WaitForIdle + submission retire strictly increasing receipts.
	{
		std::atomic<bool> Stop{false}, WaitOk{true};
		std::thread Waiter(
		    [&]
		    {
			    while (!Stop.load())
			    {
				    if (!mDevice->WaitForIdle())
				    {
					    WaitOk = false;
					    break;
				    }
				    std::this_thread::yield();
			    }
		    });
		bool Ok = true;
		uint64_t Prev = 0;
		for (uint32_t I = 0; I < 64 && Ok; ++I)
		{
			auto C = mDevice->CreateCommandList();
			Ok = bool(C) && bool(C.mValue->Open()) && bool(C.mValue->Close());
			if (Ok)
			{
				auto Sub = mDevice->ExecuteCommandList(C.mValue);
				Ok = bool(Sub) && Sub.mValue > Prev && bool(mDevice->WaitForSubmission(Sub.mValue));
				Prev = Sub.mValue;
			}
		}
		Stop = true;
		Waiter.join();
		EXPECT_TRUE(Ok && WaitOk.load());
	}

	// Repeated allocate/submit/reopen/trim returns to baseline.
	{
		ASSERT_TRUE(mDevice->WaitForIdle());
		mDevice->TrimDescriptorCaches();
		mDevice->TrimGpuAllocator();
		const auto Before = mDevice->GetResourceLifetimeStats();
		const auto BeforeMem = mDevice->GetGpuAllocatorStats();
		for (uint32_t I = 0; I < 32; ++I)
		{
			{
				auto Buf = mDevice->CreateBuffer(
				    MakeBufferDesc(4096, EArdaRHIBufferUsage::Raw | EArdaRHIBufferUsage::UnorderedAccess));
				auto Timer = mDevice->CreateTimerQuery();
				auto Cmd = mDevice->CreateCommandList();
				ASSERT_TRUE(Buf && Timer && Cmd && Cmd.mValue->Open() && Cmd.mValue->BeginTimerQuery(*Timer.mValue) &&
				    Cmd.mValue->ClearBufferUInt(*Buf.mValue, I) && Cmd.mValue->EndTimerQuery(*Timer.mValue) &&
				    Cmd.mValue->Close() && mDevice->ExecuteCommandList(Cmd.mValue) && Cmd.mValue->Reset() &&
				    Cmd.mValue->WriteBuffer(*Buf.mValue, &I, sizeof(I)) && Cmd.mValue->Close() &&
				    mDevice->ExecuteCommandList(Cmd.mValue));
			}
			ASSERT_TRUE(mDevice->WaitForIdle());
			mDevice->RunGarbageCollection();
			mDevice->TrimDescriptorCaches();
			mDevice->TrimGpuAllocator();
			const auto After = mDevice->GetResourceLifetimeStats();
			for (size_t T = 0; T < static_cast<size_t>(EArdaRHIResourceType::Count); ++T)
			{
				EXPECT_EQ(After.mLiveResources[T], Before.mLiveResources[T]) << T;
			}
			EXPECT_EQ(After.mResourceDescriptors, Before.mResourceDescriptors);
			EXPECT_EQ(After.mSamplerDescriptors, Before.mSamplerDescriptors);
			EXPECT_EQ(After.mPendingSubmissions, Before.mPendingSubmissions);
			const auto AfterMem = mDevice->GetGpuAllocatorStats();
			EXPECT_EQ(AfterMem.mHeapBytes, BeforeMem.mHeapBytes);
			EXPECT_EQ(AfterMem.mCommittedBytes, BeforeMem.mCommittedBytes);
		}
	}

	// Native format facts & dispatch limits.
	const auto& Limits = mDevice->GetLimits();
	EXPECT_TRUE(mDevice->GetFeatures()->Supports("format.support-reported"));
	EXPECT_EQ(Limits.mMaxComputeWorkGroupCount[0], D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION);
	EXPECT_EQ(Limits.mMaxTexture2D, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
	const auto Fmt = mDevice->QueryFormatSupport(EArdaRHIFormat::RGBA8UNorm);
	D3D12_FEATURE_DATA_FORMAT_SUPPORT Native{DXGI_FORMAT_R8G8B8A8_UNORM};
	ASSERT_TRUE(SUCCEEDED(
	    mProvider.mHost->mDevice->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &Native, sizeof(Native))));
	EXPECT_EQ(Fmt.mNativeFormat, DXGI_FORMAT_R8G8B8A8_UNORM);
	EXPECT_EQ(Fmt.mbTexture2D, (Native.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) != 0);
	EXPECT_EQ(Fmt.mbColorAttachment, (Native.Support1 & D3D12_FORMAT_SUPPORT1_RENDER_TARGET) != 0);
	EXPECT_EQ(Fmt.mbStorageStore, (Native.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0);
	EXPECT_TRUE(Fmt.mSampleCounts & 1);
	EXPECT_EQ(mDevice->QueryFormatSupport(EArdaRHIFormat::Unknown).mNativeFormat, 0u);
	const auto S0 = mDevice->CaptureDiagnosticSnapshot(), S1 = mDevice->CaptureDiagnosticSnapshot();
	ASSERT_TRUE(S0 && S1);
	EXPECT_EQ(S1.mValue.mBackendName, "native-d3d12");
	EXPECT_EQ(S1.mValue.mDeviceStatus, EArdaRHIResult::Success);
	ASSERT_EQ(S1.mValue.mQueues.size(), S0.mValue.mQueues.size());
	for (size_t I = 0; I < S1.mValue.mQueues.size(); ++I)
	{
		EXPECT_EQ(S1.mValue.mQueues[I].mLastSubmitted, S0.mValue.mQueues[I].mLastSubmitted);
	}
}

TEST_F(FArdaD3D12LifetimeAudit, ShaderTableKeepsBoundGenerationAndLastSuccessfulCommit)
{
	if (!mDevice->GetFeatures()->Supports("ray-tracing.pipeline"))
	{
		GTEST_SKIP() << "D3D12 ray-tracing pipelines unavailable";
	}
	auto Shader = LoadShaderArtifact(*mDevice,
	    ARDA_BACKEND_TEST_SHADER_DIR,
	    "native-d3d12",
	    "ArdaRayTracingTest",
	    "RayGen",
	    EArdaRHIShaderStage::RayGeneration);
	auto Layout =
	    MakeSingleBindingLayout(*mDevice, EArdaRHIShaderStage::AllRayTracing, EArdaRHIBindingType::StructuredBufferUAV);
	ASSERT_TRUE(Shader && Layout);
	FArdaRHIRayTracingPipelineDesc PipeDesc;
	PipeDesc.mShaders = {{"RayGen", Shader.mValue, Layout.mValue}};
	PipeDesc.mMaxPayloadSize = sizeof(uint32_t);
	PipeDesc.mMaxRecursionDepth = 1;
	auto Pipe = mDevice->CreateRayTracingPipeline(PipeDesc);
	const auto OutDesc = MakeBufferDesc(sizeof(uint32_t),
	    EArdaRHIBufferUsage::Structured | EArdaRHIBufferUsage::UnorderedAccess,
	    sizeof(uint32_t));
	auto OutA = mDevice->CreateBuffer(OutDesc), OutB = mDevice->CreateBuffer(OutDesc);
	ASSERT_TRUE(Pipe && OutA && OutB);
	auto BindA =
	    MakeSingleBindingSet(*mDevice, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, OutA.mValue.Get());
	auto BindB =
	    MakeSingleBindingSet(*mDevice, Layout.mValue, EArdaRHIBindingType::StructuredBufferUAV, OutB.mValue.Get());
	FArdaRHIShaderTableDesc TD;
	TD.mMaxEntries = 1;
	auto Table = mDevice->CreateShaderTable(Pipe.mValue, TD);
	ASSERT_TRUE(BindA && BindB && Table);

	FArdaRHIShaderTableRecordDesc Rec{EArdaRHIShaderTableRecordType::RayGeneration, 0, "RayGen"};
	Rec.mBindings = BindA.mValue;
	ASSERT_TRUE(mDevice->SetShaderTableRecord(Table.mValue, Rec) && mDevice->CommitShaderTable(Table.mValue));
	Rec.mBindings = BindB.mValue;
	ASSERT_TRUE(mDevice->SetShaderTableRecord(Table.mValue, Rec));
	BindA.mValue.Reset();

	auto Cmd = mDevice->CreateCommandList();
	ASSERT_TRUE(Cmd && Cmd.mValue->Open());
	const uint32_t Zero = 0;
	ASSERT_TRUE(Cmd.mValue->WriteBuffer(*OutA.mValue, &Zero, sizeof(Zero)) &&
	    Cmd.mValue->WriteBuffer(*OutB.mValue, &Zero, sizeof(Zero)) &&
	    Cmd.mValue->SetBufferState(*OutA.mValue, EArdaRHIResourceState::UnorderedAccess) &&
	    Cmd.mValue->SetBufferState(*OutB.mValue, EArdaRHIResourceState::UnorderedAccess));
	const FArdaRHIRayTracingState State{Table.mValue};
	ASSERT_TRUE(Cmd.mValue->SetRayTracingState(State) && mDevice->CommitShaderTable(Table.mValue) &&
	    Cmd.mValue->DispatchRays(1, 1, 1));
	eastl::vector<uint8_t> ReadA, ReadB;
	ASSERT_TRUE(Cmd.mValue->CopyBufferDeviceToHost(*OutA.mValue, ReadA, 0, sizeof(uint32_t)));

	Rec.mExportName = "MissingExport";
	ASSERT_TRUE(mDevice->SetShaderTableRecord(Table.mValue, Rec));
	D3D12_MESSAGE_ID ExpectedId = D3D12_MESSAGE_ID_GET_SHADER_IDENTIFIER_ERROR;
	D3D12_INFO_QUEUE_FILTER Filter{};
	Filter.DenyList.NumIDs = 1;
	Filter.DenyList.pIDList = &ExpectedId;
	if (mDiagnostics)
	{
		ASSERT_TRUE(SUCCEEDED(mDiagnostics->PushStorageFilter(&Filter)));
	}
	EXPECT_FALSE(mDevice->CommitShaderTable(Table.mValue));
	if (mDiagnostics)
	{
		mDiagnostics->PopStorageFilter();
	}

	ASSERT_TRUE(Cmd.mValue->SetRayTracingState(State) && Cmd.mValue->DispatchRays(1, 1, 1) &&
	    Cmd.mValue->CopyBufferDeviceToHost(*OutB.mValue, ReadB, 0, sizeof(uint32_t)) && Cmd.mValue->Close() &&
	    mDevice->ExecuteCommandList(Cmd.mValue));
	for (const auto* Rb : {&ReadA, &ReadB})
	{
		uint32_t Val = 0;
		ASSERT_EQ(Rb->size(), sizeof(Val));
		std::memcpy(&Val, Rb->data(), sizeof(Val));
		EXPECT_EQ(Val, 0xA11CEu);
	}
}

TEST_F(FArdaD3D12LifetimeAudit, SparseRemapPrefixAndFailedSignalLifetime)
{
	if (!mDevice->GetFeatures()->Supports("resource.reserved-buffer"))
	{
		GTEST_SKIP() << "D3D12 reserved buffers unavailable";
	}
	constexpr uint64_t Tile = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
	// Unmapped heap owners release only when fully unmapped.
	{
		auto BD = MakeBufferDesc(Tile * 2, EArdaRHIBufferUsage::None);
		BD.mbTiled = true;
		auto Buf = mDevice->CreateBuffer(BD);
		FArdaRHIHeapDesc HD;
		HD.mCapacity = Tile * 2;
		auto HA = mDevice->CreateHeap(HD), HB = mDevice->CreateHeap(HD);
		ASSERT_TRUE(Buf && HA && HB);
		auto RelA = eastl::make_shared<std::atomic<bool>>(false), RelB = eastl::make_shared<std::atomic<bool>>(false);
		const GUID ProbeId{0x10844ea8, 0x8f51, 0x4b78, {0x83, 0x53, 0x5f, 0x6a, 0x47, 0xc7, 0x5d, 0x4c}};
		ASSERT_TRUE(SUCCEEDED(AttachHeapProbe(HA.mValue, ProbeId, RelA)) &&
		    SUCCEEDED(AttachHeapProbe(HB.mValue, ProbeId, RelB)));
		FArdaRHIBufferTileMapping M;
		M.mByteSize = Tile * 2;
		M.mHeap = HA.mValue;
		ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf.mValue, {M}, EArdaRHIQueueType::Graphics));
		HA.mValue.Reset();
		M.mHeap = HB.mValue;
		M.mByteSize = Tile;
		ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf.mValue, {M}, EArdaRHIQueueType::Compute));
		HB.mValue.Reset();
		M.mHeap.Reset();
		EXPECT_FALSE(RelA->load() || RelB->load());
		M.mbCommit = false;
		auto Inv = M;
		Inv.mBufferOffset = Tile * 2;
		EXPECT_FALSE(mDevice->UpdateBufferTileMappings(Buf.mValue, {M, Inv}, EArdaRHIQueueType::Graphics));
		EXPECT_FALSE(RelB->load());
		M.mBufferOffset = Tile;
		ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf.mValue, {M}, EArdaRHIQueueType::Graphics));
		mDevice->RunGarbageCollection();
		mDevice->TrimGpuAllocator();
		EXPECT_TRUE(RelA->load() && !RelB->load());
		M.mBufferOffset = 0;
		ASSERT_TRUE(mDevice->UpdateBufferTileMappings(Buf.mValue, {M}, EArdaRHIQueueType::Compute));
		mDevice->RunGarbageCollection();
		mDevice->TrimGpuAllocator();
		EXPECT_TRUE(RelB->load());
	}

	// Reserved prefix preserves data across resize and extreme requests.
	{
		auto BD = MakeBufferDesc(Tile * 4, EArdaRHIBufferUsage::None);
		BD.mbTiled = true;
		auto Buf = mDevice->CreateBuffer(BD);
		ASSERT_TRUE(Buf && mDevice->CommitReservedResource(Buf.mValue, Tile, EArdaRHIQueueType::Graphics));
		const uint32_t Expected = 0xABCD1234;
		ASSERT_TRUE(SubmitAndWait(*mDevice,
		    [&](IArdaRHICommandList& C)
		    {
			    return C.WriteBuffer(*Buf.mValue, &Expected, sizeof(Expected));
		    }));
		for (uint64_t Bytes : {Tile, Tile * 2, Tile * 2, Tile, Tile * 3, UINT64_MAX, UINT64_MAX - 1})
		{
			ASSERT_TRUE(mDevice->CommitReservedResource(Buf.mValue, Bytes, EArdaRHIQueueType::Compute));
			auto Rb = ReadbackBuffer<uint32_t>(*mDevice, *Buf.mValue, 1);
			ASSERT_TRUE(Rb);
			EXPECT_EQ(Rb.mValue[0], Expected) << Bytes;
		}
		ASSERT_TRUE(mDevice->CommitReservedResource(Buf.mValue, 0, EArdaRHIQueueType::Graphics));
	}

	// Failed sparse signal retains intermediate heap & shutdown lifetime until retired.
	{
		ASSERT_TRUE(mDevice->WaitForIdle());
		mDevice.Reset();
		ShutdownBackend();
		auto* Queue = new FArdaD3D12AuditQueue(mProvider.mHost->mQueue.Get());
		mProvider.mQueueOverride.Attach(Queue);
		auto LifeRel = eastl::make_shared<std::atomic<bool>>(false);
		mProvider.mLifetimeOverride = eastl::shared_ptr<void>(mProvider.mHost.get(),
		    [Host = mProvider.mHost, LifeRel](void*)
		    {
			    *LifeRel = true;
		    });
		ARDA_REQUIRE_BACKEND();
		mDevice = GetDevice();
		auto BD = MakeBufferDesc(Tile, EArdaRHIBufferUsage::None);
		BD.mbTiled = true;
		auto Buf = mDevice->CreateBuffer(BD);
		FArdaRHIHeapDesc HD;
		HD.mCapacity = Tile;
		auto HA = mDevice->CreateHeap(HD), HB = mDevice->CreateHeap(HD);
		ASSERT_TRUE(Buf && HA && HB);
		auto HeapRel = eastl::make_shared<std::atomic<bool>>(false);
		const GUID ProbeId{0x995cb530, 0x441e, 0x4bc5, {0x80, 0x3a, 0xce, 0x9f, 0x82, 0xe3, 0x2e, 0x74}};
		ASSERT_TRUE(SUCCEEDED(AttachHeapProbe(HA.mValue, ProbeId, HeapRel)));

		struct FArdaSignalFailureGuard
		{
			ComPtr<FArdaD3D12AuditQueue> mQueue;
			ComPtr<ID3D12Fence> mGate;

			~FArdaSignalFailureGuard()
			{
				mQueue->mbFailSignal = false;
				(void)mGate->Signal(1);
			}
		} Guard{Queue, mProvider.mHost->mGate};

		ASSERT_TRUE(SUCCEEDED(Queue->Wait(mProvider.mHost->mGate.Get(), 1)));
		Queue->mbFailSignal = true;
		FArdaRHIBufferTileMapping MA;
		MA.mByteSize = Tile;
		MA.mHeap = HA.mValue;
		auto MB = MA;
		MB.mHeap = HB.mValue;
		EXPECT_FALSE(mDevice->UpdateBufferTileMappings(Buf.mValue, {MA, MB}, EArdaRHIQueueType::Graphics));
		MA.mHeap.Reset();
		MB.mHeap.Reset();
		HA.mValue.Reset();
		HB.mValue.Reset();
		mDevice->TrimGpuAllocator();
		EXPECT_FALSE(HeapRel->load());
		Buf.mValue.Reset();
		mDevice.Reset();
		ShutdownBackend();
		mProvider.mLifetimeOverride.reset();
		EXPECT_FALSE(LifeRel->load() || HeapRel->load());
		Queue->mbFailSignal = false;
		ASSERT_TRUE(SUCCEEDED(mProvider.mHost->mGate->Signal(1)));
		mProvider.mQueueOverride.Reset();
		ARDA_REQUIRE_BACKEND();
		mDevice = GetDevice();
		ASSERT_TRUE(mDevice->WaitForIdle());
		mDevice->RunGarbageCollection();
		EXPECT_TRUE(LifeRel->load() && HeapRel->load());
	}
}

TEST_F(FArdaD3D12LifetimeAudit, PartialInitFenceFailureDredAndFramebufferViews)
{
	// Partial initialization fence failure cleans up and can retry.
	ASSERT_TRUE(mDevice->WaitForIdle());
	mDevice.Reset();
	ShutdownBackend();
	for (uint32_t FailedFence = 1; FailedFence <= ArdaRHIQueueTypeCount; ++FailedFence)
	{
		auto* Injected = new FArdaD3D12AuditDevice(mProvider.mHost->mDevice.Get());
		Injected->mFailFenceCall = FailedFence;
		mProvider.mDeviceOverride.Attach(Injected);
		EXPECT_FALSE(InitializeBackend());
		EXPECT_EQ(Injected->mFenceCalls, FailedFence);
		ShutdownBackend();
	}
	mProvider.mDeviceOverride.Reset();
	ARDA_REQUIRE_BACKEND();
	mDevice = GetDevice();
	ASSERT_TRUE(mDevice);

	// Injected DRED snapshot bounding + framebuffer mip/layer/read-only depth views.
	auto* Observed = new FArdaD3D12AuditDevice(mProvider.mHost->mDevice.Get());
	ReinitWithDeviceOverride(Observed);
	Observed->mRemovedReason = DXGI_ERROR_DEVICE_REMOVED;
	Observed->mDredOverride.Attach(new FArdaD3D12AuditDred());
	auto Snap = mDevice->CaptureDiagnosticSnapshot();
	ASSERT_TRUE(Snap);
	EXPECT_EQ(Snap.mValue.mNativeErrorCode, DXGI_ERROR_DEVICE_REMOVED);
	EXPECT_EQ(Snap.mValue.mDeviceStatus, EArdaRHIResult::BackendFailure);
	EXPECT_TRUE(Snap.mValue.mbNativeFaultDataAvailable && Snap.mValue.mbTruncated);
	EXPECT_EQ(Snap.mValue.mBreadcrumbs.size(), ArdaRHIMaxDiagnosticEntries);
	for (const auto& B : Snap.mValue.mBreadcrumbs)
	{
		EXPECT_LE(B.size(), 1024u);
	}
	ASSERT_EQ(Snap.mValue.mFaults.size(), 2u);
	EXPECT_EQ(Snap.mValue.mFaults[0].mAddress, 0xABC000u);
	Observed->mDredOverride.Reset();
	Observed->mRemovedReason = S_OK;
	EXPECT_NE(Snap.mValue.mFaults[1].mDescription.find("Injected live buffer"), eastl::string::npos);

	auto ColorDesc = MakeTextureDesc(16, 16, EArdaRHIFormat::RGBA8UNorm, EArdaRHITextureUsage::RenderTarget, "", 3);
	ColorDesc.mArraySize = 3;
	ColorDesc.mDimension = EArdaRHITextureDimension::Texture2DArray;
	auto DepthDesc = ColorDesc;
	DepthDesc.mFormat = EArdaRHIFormat::D24S8;
	DepthDesc.mUsage = EArdaRHITextureUsage::DepthStencil;
	auto Color = mDevice->CreateTexture(ColorDesc), Depth = mDevice->CreateTexture(DepthDesc);
	ASSERT_TRUE(Color && Depth);
	FArdaRHIFramebufferAttachment Att;
	Att.mSubresources = {1, 1, 1, 1};
	FArdaRHIFramebufferDesc Desc;
	Desc.mColorAttachments = {{Color.mValue, Att}};
	Att.mbReadOnly = true;
	Desc.mDepthAttachment = {Depth.mValue, Att};
	const auto R0 = Observed->mRtvCount, D0 = Observed->mDsvCount;
	ASSERT_TRUE(mDevice->CreateFramebuffer(Desc));
	EXPECT_EQ(Observed->mRtvCount, R0 + 1);
	EXPECT_EQ(Observed->mDsvCount, D0 + 1);
	EXPECT_EQ(Observed->mLastRtv.Format, DXGI_FORMAT_R8G8B8A8_UNORM);
	EXPECT_EQ(Observed->mLastRtv.ViewDimension, D3D12_RTV_DIMENSION_TEXTURE2DARRAY);
	EXPECT_EQ(Observed->mLastRtv.Texture2DArray.MipSlice, 1u);
	EXPECT_EQ(Observed->mLastRtv.Texture2DArray.FirstArraySlice, 1u);
	EXPECT_EQ(Observed->mLastRtv.Texture2DArray.ArraySize, 1u);
	EXPECT_EQ(Observed->mLastDsv.Format, DXGI_FORMAT_D24_UNORM_S8_UINT);
	EXPECT_EQ(Observed->mLastDsv.Flags, D3D12_DSV_FLAG_READ_ONLY_DEPTH | D3D12_DSV_FLAG_READ_ONLY_STENCIL);
	ASSERT_TRUE(mDevice->CreateFramebuffer(Desc));
	EXPECT_EQ(Observed->mRtvCount, R0 + 1);
	EXPECT_EQ(Observed->mDsvCount, D0 + 1);
	Desc.mDepthAttachment.mAttachment.mbReadOnly = false;
	ASSERT_TRUE(mDevice->CreateFramebuffer(Desc));
	EXPECT_EQ(Observed->mDsvCount, D0 + 2);
	EXPECT_EQ(Observed->mLastDsv.Flags, D3D12_DSV_FLAG_NONE);
	Desc.mDepthAttachment.mAttachment.mSubresources.mPlaneCount = 1;
	EXPECT_EQ(mDevice->CreateFramebuffer(Desc).mStatus.mCode, EArdaRHIResult::Unsupported);
	EXPECT_EQ(Observed->mDsvCount, D0 + 2);
}
#endif
