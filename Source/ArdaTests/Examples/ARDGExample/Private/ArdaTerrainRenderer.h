#pragma once

#include "ArdaExampleGlfwWindow.h"
#include "Nodes/ArdaTerrainNodes.h"
#include "ArdaMath.h"
#include "RHI/Scheduling/ArdaSwapChain.h"
#include "ArdaDependencyGraph.h"

#include <filesystem>
#include <EASTL/string.h>
#include <memory>
#include <vector>

namespace arda
{
	class FArdaTerrainRenderer
	{
	public:
		FArdaTerrainRenderer();
		~FArdaTerrainRenderer();
		void ReleaseFrameGraphs();
		/** Enable initial geometry, gradient and rendered contour readbacks for explicit verification runs. */
		bool Initialize(arda::FArdaRHIDeviceRef device,
		    arda::EArdaRHIFormat swapChainFormat,
		    bool bVerifyTerrain = false);
		void UpdateCamera(float forward, float right, float lookX, float lookY, float deltaSeconds);
		bool RenderFrame(arda::IArdaSwapChain& swapChain);

		[[nodiscard]] const eastl::string& GetError() const
		{
			return mError;
		}

	private:
		struct FArdaFrameGraph;
		bool CreateFrameGraph(const FArdaRHITextureRef& Color,
		    uint32_t Width,
		    uint32_t Height,
		    bool bCaptureStages = false);
		void DiagnoseTerrainFailure(FArdaFrameGraph& Frame, uint32_t Width, uint32_t Height);

		arda::FArdaRHIDeviceRef mDevice;

		FArdaExampleFreeCamera mCamera{{-0.96875f, -0.96875f, 0.8125f}, 0.78539816f, -0.67453292f};
		float mElapsedSeconds = 0.0f;
		bool mbVerifyTerrain = false;
		bool mbTerrainReadbackValidated = false;

		std::vector<std::unique_ptr<FArdaFrameGraph>> mFrameGraphs;
		eastl::string mError;
	};
}
