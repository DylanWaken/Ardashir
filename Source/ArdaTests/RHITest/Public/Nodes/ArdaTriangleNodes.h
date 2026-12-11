#pragma once

#include "Graph/Node/ArdaNodeDefinition.h"

namespace arda
{
	struct FArdaTriangleVertex
	{
		float mPosition[2];
		float mColor[3];
	};

	constexpr FArdaTriangleVertex ArdaTriangleVertices[] = {{{0.0f, 0.6f}, {1.0f, 0.1f, 0.1f}},
	    {{0.6f, -0.6f}, {0.1f, 1.0f, 0.1f}},
	    {{-0.6f, -0.6f}, {0.1f, 0.2f, 1.0f}}};
	constexpr uint16_t ArdaTriangleIndices[] = {0, 1, 2};

	/** Physical geometry inputs consumed by the vertex stage. */
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTriangleVertexParameters)
		ARDA_NODE_BUFFER(mVertices, EArdaDependencyAccess::Read, EArdaRHIResourceState::VertexBuffer)
		ARDA_NODE_BUFFER(mIndices, EArdaDependencyAccess::Read, EArdaRHIResourceState::IndexBuffer)
	ARDA_END_NODE_PARAMETER_STRUCT()

	/** Rasterization consumes logical vertex results without allocating an intermediate buffer. */
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTriangleRasterParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphVertices, mInput)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mWidth, 0)
		ARDA_NODE_PARAMETER_WITH_DEFAULT(uint32_t, mHeight, 0)
	ARDA_END_NODE_PARAMETER_STRUCT()

	/** The pixel stage consumes interpolated fragments and writes the acquired color target. */
	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTrianglePixelParameters)
		ARDA_NODE_STAGE_INPUT(FArdaGraphFragments, mInput)
		ARDA_NODE_COLOR_TARGET(mColor)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTriangleVertexUploadParameters)
		ARDA_NODE_BUFFER(mVertices, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
	ARDA_END_NODE_PARAMETER_STRUCT()

	ARDA_BEGIN_NODE_PARAMETER_STRUCT(FArdaTriangleIndexUploadParameters)
		ARDA_NODE_BUFFER(mIndices, EArdaDependencyAccess::Write, EArdaRHIResourceState::CopyDest)
	ARDA_END_NODE_PARAMETER_STRUCT()

	class FArdaTriangleVertexUploadNode final : public TArdaNodeDefinition<FArdaTriangleVertexUploadNode,
	                                                FArdaTriangleVertexUploadParameters,
	                                                EArdaNodeType::Copy>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTriangleVertexUploadNode, TriangleVertexUpload);

	class FArdaTriangleIndexUploadNode final : public TArdaNodeDefinition<FArdaTriangleIndexUploadNode,
	                                               FArdaTriangleIndexUploadParameters,
	                                               EArdaNodeType::Copy>
	{
	public:
		static FArdaDependencyNodeMetadata GetMetadata();
		static FArdaRHIStatus Record(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTriangleIndexUploadNode, TriangleIndexUpload);

	class FArdaTriangleVertexNode final
	    : public TArdaNodeDefinition<FArdaTriangleVertexNode, FArdaTriangleVertexParameters, EArdaNodeType::Vertex>
	{
	public:
		struct FArdaState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance,
		    FArdaGraphicsWork& Work);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTriangleVertexNode, TriangleVS);

	class FArdaTriangleRasterNode final
	    : public TArdaNodeDefinition<FArdaTriangleRasterNode, FArdaTriangleRasterParameters, EArdaNodeType::Raster>
	{
	public:
		struct FArdaState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance,
		    FArdaGraphicsWork& Work);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTriangleRasterNode, TriangleRasterize);

	class FArdaTrianglePixelNode final
	    : public TArdaNodeDefinition<FArdaTrianglePixelNode, FArdaTrianglePixelParameters, EArdaNodeType::Pixel>
	{
	public:
		struct FArdaState;
		static FArdaDependencyNodeMetadata GetMetadata();
		static TArdaRHIResult<eastl::shared_ptr<const FArdaState>> Prepare(FArdaRHIDeviceRef Device);
		static FArdaDependencyNodeDesc Describe(const FArdaParameters& Parameters, const FArdaState& State);
		static FArdaRHIStatus ConfigureGraphics(FArdaDependencyExecutionContext& Context,
		    const FArdaParameters& Parameters,
		    const FArdaState& State,
		    FArdaInstanceState& Instance,
		    FArdaGraphicsWork& Work);
	};

	ARDA_DECLARE_GRAPH_NODE(FArdaTrianglePixelNode, TrianglePS);
}
