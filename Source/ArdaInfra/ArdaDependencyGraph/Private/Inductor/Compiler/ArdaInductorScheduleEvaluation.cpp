#include "Inductor/Compiler/ArdaInductorCompilerInternal.h"

namespace arda::inductor_detail
{
	namespace
	{
		bool IsExternalRequest(const FArdaMemoryRequest& Q)
		{
			return Q.mExternalBuffer || Q.mExternalTexture || Q.mExternalAccelerationStructure;
		}

		void AddOwnedRequestBytes(uint64_t& Total, const FArdaMemoryRequest& Q, uint32_t FramesInFlight)
		{
			const uint64_t Copies = Q.mbPersistent ? 1 : FramesInFlight;
			if (Q.mRequirements.mSize > UINT64_MAX / Copies || !AddBytes(Total, Q.mRequirements.mSize * Copies))
			{
				Total = UINT64_MAX;
			}
		}

		/** Candidate state shared by the memory, ordering and evaluation rules. */
		struct FArdaScheduleSearch
		{
			FArdaDependencyGraph::FArdaImpl& mGraph;
			eastl::vector<FArdaHandle> mNodes;
			eastl::vector<FArdaMemoryRequest> mRequests;
			eastl::unordered_map<uint32_t, size_t> mIndices;
			eastl::vector<eastl::vector<size_t>> mPred, mNext, mUses;
			eastl::vector<double> mCritical;
			EArdaInductorObjective mObjective;
			EArdaInductorSearchMode mSearchMode;
			uint32_t mMaxSearchStates;
			uint64_t mWorkspace = 0;
			uint64_t mBestBytes = UINT64_MAX;
			double mBestCost = eastl::numeric_limits<double>::infinity();
			eastl::vector<FArdaHandle> mBestOrder;
			FArdaMemoryPlan mBestPlan;
			FArdaInductorCompileResult& mResult;
			uint64_t mStates = 0;
			bool mbComplete = false;
			bool mbExhausted = false;
			bool mbHasBestPlan = false;
			FArdaRHIStatus mLastPlanFailure;

			FArdaScheduleSearch(FArdaDependencyGraph::FArdaImpl& Graph,
			    eastl::vector<FArdaHandle> Nodes,
			    FArdaInductorCompileResult& Result)
			    : mGraph(Graph),
			      mNodes(eastl::move(Nodes)),
			      mResult(Result),
			      mObjective(Graph.mOptions.mObjective),
			      mSearchMode(Graph.mOptions.mSearchMode),
			      mMaxSearchStates(Graph.mOptions.mMaxSearchStates)
			{
			}

			bool ShouldSerialize() const
			{
				return mGraph.mOptions.mMaxVramBytes || mObjective == EArdaInductorObjective::Memory;
			}

			FArdaRHIStatus Initialize()
			{
				if (auto Status = ValidateResourceUsage(mGraph); !Status)
				{
					return Status;
				}
				mPred.resize(mNodes.size());
				mNext.resize(mNodes.size());
				mUses.resize(mNodes.size());
				mCritical.resize(mNodes.size());
				for (size_t I = 0; I < mNodes.size(); ++I)
				{
					mIndices.emplace(mNodes[I].GetIndex(), I);
				}
				mRequests.resize(mGraph.mResources.size());
				for (uint32_t R = 0; R < mRequests.size(); ++R)
				{
					auto& Q = mRequests[R];
					const auto& D = mGraph.mResources[R];
					Q.mIdentifier = R;
					Q.mKind = D.mExternalAccelerationStructure ? EArdaMemoryKind::AccelerationStructure
					    : D.mbTexture                          ? EArdaMemoryKind::Texture
					                                           : EArdaMemoryKind::Buffer;
					Q.mBufferDesc = D.mBuffer;
					Q.mTextureDesc = D.mTexture;
					Q.mExternalBuffer = D.mExternalBuffer;
					Q.mExternalTexture = D.mExternalTexture;
					Q.mExternalAccelerationStructure = D.mExternalAccelerationStructure;
					Q.mbPersistent = D.mbPersistent || D.mbOutput;
					if (D.mbPersistent)
					{
						if (R < mGraph.mCompile.mExecution->mPersistentBuffers.size() &&
						    mGraph.mCompile.mExecution->mPersistentBuffers[R])
						{
							Q.mExternalBuffer = mGraph.mCompile.mExecution->mPersistentBuffers[R];
						}
						if (R < mGraph.mCompile.mExecution->mPersistentTextures.size() &&
						    mGraph.mCompile.mExecution->mPersistentTextures[R])
						{
							Q.mExternalTexture = mGraph.mCompile.mExecution->mPersistentTextures[R];
						}
					}
					// Both imports and persistent allocations are retained even when all users are culled.
					Q.mbUsed = IsExternalRequest(Q);
				}
				// Parameters remain owned by the persistent IR when a node is culled, including adapter workspaces.
				for (const auto Handle : mGraph.mTopology.GetNodes())
				{
					if (!AddBytes(mWorkspace, mGraph.mCompile.mNodes.at(Handle).mDesc.mWorkspaceBytes))
					{
						return Error("Declared adapter workspace sum overflows.");
					}
				}
				for (size_t I = 0; I < mNodes.size(); ++I)
				{
					const auto& N = mGraph.mTopology.TryGetNode(mNodes[I])->mPayload;
					eastl::vector<eastl::shared_ptr<const IArdaNativeComputeProvider>> Providers;
					const auto Operand = N.mDefinition->mNativeRegistry
					    ? N.mDefinition->mNativeRegistry->FindOperand(N.mDefinition->mName.c_str())
					    : nullptr;
					if (mGraph.mCompile.mExecution->mDevice && Operand && !Operand->mbRequiresRegisteredConversions &&
					    !HasArdaNativeResourceConversions(*Operand))
					{
						const auto& Routes = mGraph.mCompile.mNodes.at(mNodes[I]).mNativeRoutes;
						const auto AddProvider = [&](EArdaRHIQueueType Queue)
						{
							const auto& Route = Routes[GetArdaRHIQueueIndex(Queue)];
							if (Route.mSelection && !Route.mProviderId.empty())
							{
								auto Provider = N.mDefinition->mNativeRegistry->FindProvider(Route.mProviderId.c_str());
								if (Provider &&
								    eastl::find(Providers.begin(), Providers.end(), Provider) == Providers.end())
								{
									Providers.push_back(eastl::move(Provider));
								}
							}
						};
						AddProvider(EArdaRHIQueueType::Graphics);
						if (mGraph.mOptions.mbEnableAsyncCompute)
						{
							AddProvider(EArdaRHIQueueType::Compute);
						}
					}
					for (auto E : mGraph.mTopology.GetIncomingEdges(mNodes[I]))
					{
						auto P = mIndices.find(mGraph.mTopology.TryGetEdge(E)->mFrom.GetIndex());
						if (P != mIndices.end())
						{
							mPred[I].push_back(P->second);
							mNext[P->second].push_back(I);
						}
					}
					for (const auto& A : mGraph.GetNodeDescription(N).mAccesses)
					{
						const auto R = A.mResource.mIndex;
						auto& Request = mRequests[R];
						Request.mbUsed = true;
						for (const auto& Provider : Providers)
						{
							if (Request.mKind == EArdaMemoryKind::Texture && !Request.mExternalTexture)
							{
								Provider->ConfigureTexture(Request.mTextureDesc);
							}
							else if (Request.mKind == EArdaMemoryKind::Buffer && !Request.mExternalBuffer)
							{
								Provider->ConfigureBuffer(Request.mBufferDesc);
							}
						}
						if (eastl::find(mUses[I].begin(), mUses[I].end(), R) == mUses[I].end())
						{
							mUses[I].push_back(R);
						}
					}
					if (mGraph.GetNodeDescription(N).mTransientWorkspaceBytes)
					{
						FArdaMemoryRequest Scratch;
						Scratch.mIdentifier = static_cast<uint32_t>(mRequests.size());
						Scratch.mbUsed = true;
						Scratch.mKind = EArdaMemoryKind::Buffer;
						Scratch.mBufferDesc.mByteSize = mGraph.GetNodeDescription(N).mTransientWorkspaceBytes;
						Scratch.mBufferDesc.mUsage = EArdaRHIBufferUsage::UnorderedAccess | EArdaRHIBufferUsage::Raw;
						Scratch.mTextureDesc.mUsage = EArdaRHITextureUsage::None;
						Scratch.mBufferDesc.mInitialState = EArdaRHIResourceState::Common;
						Scratch.mbAllowHeapPlacement = true;
						mResult.mWorkspaceResourceIds.emplace(mNodes[I].GetIndex(), Scratch.mIdentifier);
						mUses[I].push_back(Scratch.mIdentifier);
						mRequests.push_back(eastl::move(Scratch));
					}
				}
				if (mGraph.mCompile.mExecution->mDevice)
				{
					if (auto S = DescribeArdaMemory(*mGraph.mCompile.mExecution->mDevice, mRequests); !S)
					{
						return S;
					}
				}
				else
				{
					if (mGraph.mOptions.mMaxVramBytes)
					{
						return Error("A hard VRAM budget requires a device and native allocation requirements.");
					}
					for (auto& Q : mRequests)
					{
						if (!Q.mbUsed)
						{
							continue;
						}
						uint64_t Bytes = Q.mExternalAccelerationStructure
						    ? eastl::max<uint64_t>(1,
						          Q.mExternalAccelerationStructure->GetMemoryAllocationInfo().mByteSize)
						    : Q.mBufferDesc.mByteSize;
						if (Q.mKind == EArdaMemoryKind::Texture)
						{
							const auto& D = Q.mTextureDesc;
							const auto& F = GetArdaRHIFormatInfo(D.mFormat);
							Bytes = 0;
							for (uint32_t M = 0; M < D.mMipLevels; ++M)
							{
								uint64_t B = (uint64_t(GetArdaRHITextureMipExtent(D.mWidth, M)) + F.mBlockWidth - 1) /
								    F.mBlockWidth;
								for (uint64_t X : {uint64_t((uint64_t(GetArdaRHITextureMipExtent(D.mHeight, M)) +
								                                F.mBlockHeight - 1) /
								                       F.mBlockHeight),
								         uint64_t(GetArdaRHITextureMipExtent(D.mDepth, M)),
								         uint64_t(D.mArraySize),
								         uint64_t(F.mBytesPerBlock),
								         uint64_t(D.mSampleCount)})
								{
									if (X && B > UINT64_MAX / X)
									{
										return Error("Logical texture size overflows.");
									}
									B *= X;
								}
								if (!AddBytes(Bytes, B))
								{
									return Error("Logical texture size overflows.");
								}
							}
						}
						Q.mRequirements = {Bytes, 1, 1};
					}
				}
				auto Topo = mGraph.mTopology.TopologicalSort().mOrder;
				for (auto It = Topo.rbegin(); It != Topo.rend(); ++It)
				{
					auto Found = mIndices.find(It->GetIndex());
					if (Found == mIndices.end())
					{
						continue;
					}
					const auto I = Found->second;
					double Tail = 0;
					for (auto J : mNext[I])
					{
						Tail = eastl::max(Tail, mCritical[J]);
					}
					mCritical[I] = Tail + NodeCost(mGraph, mGraph.mTopology.TryGetNode(*It)->mPayload);
				}
				return {};
			}

			void Evaluate(const eastl::vector<size_t>& Order, bool Serialize)
			{
				// Under a cap, a larger parallel pool may still fit and be faster than
				// the allocator's serialization-for-reuse candidate. Evaluate both policies.
				if (Serialize && mObjective == EArdaInductorObjective::Efficiency)
				{
					Evaluate(Order, false);
				}
				++mResult.mSchedulesExamined;
				auto Q = mRequests;
				for (auto& R : Q)
				{
					R.mFirstUse = UINT32_MAX;
					R.mLastUse = 0;
					R.mFirstUseNodes.clear();
					R.mLastUseNodes.clear();
				}
				for (uint32_t P = 0; P < Order.size(); ++P)
				{
					for (auto R : mUses[Order[P]])
					{
						auto& V = Q[R];
						V.mFirstUse = eastl::min(V.mFirstUse, P);
						V.mLastUse = P;
						// Every user participates: cross-queue lifetimes require a dependency proof, not ordinal coincidence.
						V.mLastUseNodes.push_back(mNodes[Order[P]].GetIndex());
					}
				}
				for (auto& R : Q)
				{
					if (R.mbUsed)
					{
						if (R.mFirstUse == UINT32_MAX)
						{
							R.mFirstUse = R.mLastUse = 0;
						}
						else
						{
							R.mFirstUseNodes.push_back(mNodes[Order[R.mFirstUse]].GetIndex());
						}
					}
				}
				FArdaMemoryOptions O;
				O.mFrameCount = mGraph.mOptions.mFramesInFlight;
				O.mbAllowSerialization = Serialize;
				O.mWorkspaceBytes = mWorkspace;
				O.mBudgetBytes = mGraph.mOptions.mMaxVramBytes ? mGraph.mOptions.mMaxVramBytes : UINT64_MAX;
				O.mHappensBeforeContext = this;
				O.mHappensBefore = [](void* Context, uint32_t A, uint32_t B)
				{
					auto& S = *static_cast<FArdaScheduleSearch*>(Context);
					return S.mGraph.mTopology.IsReachable(S.mNodes[S.mIndices.at(A)], S.mNodes[S.mIndices.at(B)]);
				};
				auto P = PlanArdaMemory(Q, O);
				if (!P)
				{
					mLastPlanFailure = P.mStatus;
					return;
				}
				FArdaInductorCompileResult Candidate;
				for (const auto I : Order)
				{
					Candidate.mExecutionOrder.push_back(mNodes[I]);
				}
				for (const auto& Edge : P.mValue.mAliasEdges)
				{
					Candidate.mMemoryDependencies.push_back(
					    {mNodes[mIndices.at(Edge.mProducer)], mNodes[mIndices.at(Edge.mConsumer)]});
				}
				if (auto Status = AssignQueues(mGraph, Candidate); !Status)
				{
					mLastPlanFailure = Status;
					return;
				}
				eastl::vector<double> Finish(mNodes.size(), 0);
				eastl::vector<eastl::vector<size_t>> ExtraPred(mNodes.size());
				for (const auto& Edge : P.mValue.mAliasEdges)
				{
					ExtraPred[mIndices.at(Edge.mConsumer)].push_back(mIndices.at(Edge.mProducer));
				}
				double QueueEnd[ArdaRHIQueueTypeCount]{};
				uint64_t Handoffs = 0;
				bool HavePrevious = false, PreviousContextSwitch = false;
				for (size_t Position = 0; Position < Order.size(); ++Position)
				{
					const auto Index = Order[Position];
					const auto& Node = mGraph.mTopology.TryGetNode(mNodes[Index])->mPayload;
					double Ready = 0;
					for (const auto Pred : mPred[Index])
					{
						Ready = eastl::max(Ready, Finish[Pred]);
					}
					for (const auto Pred : ExtraPred[Index])
					{
						Ready = eastl::max(Ready, Finish[Pred]);
					}
					if (IsDeclaration(mGraph, Node))
					{
						Finish[Index] = Ready;
						continue;
					}
					const auto QueueIndex = GetArdaRHIQueueIndex(Candidate.mQueues[Position]);
					Finish[Index] = eastl::max(Ready, QueueEnd[QueueIndex]) + NodeCost(mGraph, Node);
					QueueEnd[QueueIndex] = Finish[Index];
					const bool ContextSwitch = UsesContextSwitch(mGraph.mCompile, Node, Candidate.mQueues[Position]);
					if (HavePrevious && PreviousContextSwitch != ContextSwitch)
					{
						++Handoffs;
					}
					HavePrevious = true;
					PreviousContextSwitch = ContextSwitch;
				}
				double Cost = double(Handoffs) * mGraph.mOptions.mNativeHandoffCost;
				for (const auto& Activation : P.mValue.mAliasActivations)
				{
					if (Q[Activation.mResource].mKind == EArdaMemoryKind::Texture)
					{
						Cost += 2.0 * mGraph.mOptions.mAliasSubmissionCost;
					}
				}
				Cost += *eastl::max_element(QueueEnd, QueueEnd + ArdaRHIQueueTypeCount);
				const bool Memory = mObjective == EArdaInductorObjective::Memory;
				const uint64_t Bytes = P.mValue.mTotalBytes;
				const bool Better = Memory ? (Bytes < mBestBytes || (Bytes == mBestBytes && Cost < mBestCost))
				                           : (Cost < mBestCost || (Cost == mBestCost && Bytes < mBestBytes));
				if (mbHasBestPlan && !Better)
				{
					return;
				}
				mBestBytes = Bytes;
				mBestCost = Cost;
				mResult.mEstimatedExecutionCost = Cost;
				mbHasBestPlan = true;
				mBestPlan = eastl::move(P.mValue);
				mBestOrder.clear();
				for (auto I : Order)
				{
					mBestOrder.push_back(mNodes[I]);
				}
				uint64_t Base = mWorkspace;
				if (!AddBytes(Base, mBestPlan.mExternalBytes))
				{
					Base = UINT64_MAX;
				}
				uint64_t Peak = Base;
				for (uint32_t Pos = 0; Pos < Order.size(); ++Pos)
				{
					uint64_t Live = Base;
					for (const auto& R : Q)
					{
						if (R.mbUsed && !IsExternalRequest(R) &&
						    (R.mbPersistent || (R.mFirstUse <= Pos && Pos <= R.mLastUse)))
						{
							AddOwnedRequestBytes(Live, R, mGraph.mOptions.mFramesInFlight);
						}
					}
					Peak = eastl::max(Peak, Live);
				}
				mResult.mPeakLiveBytes = Peak;
			}

			void Greedy(bool Memory)
			{
				eastl::vector<size_t> Degree;
				for (const auto& P : mPred)
				{
					Degree.push_back(P.size());
				}
				eastl::vector<uint32_t> Remaining(mRequests.size());
				for (const auto& Uses : mUses)
				{
					for (auto R : Uses)
					{
						++Remaining[R];
					}
				}
				eastl::vector<bool> Seen(mRequests.size(), false), Done(mNodes.size(), false);
				eastl::vector<size_t> Order;
				while (Order.size() < mNodes.size())
				{
					size_t Best = SIZE_MAX;
					long double BestScore = -eastl::numeric_limits<long double>::infinity();
					for (size_t I = 0; I < mNodes.size(); ++I)
					{
						if (!Done[I] && !Degree[I])
						{
							long double Score = static_cast<long double>(mCritical[I]);
							if (Memory)
							{
								Score = 0;
								for (auto R : mUses[I])
								{
									const auto& Q = mRequests[R];
									if (Q.mbPersistent || IsExternalRequest(Q))
									{
										continue;
									}
									if (!Seen[R])
									{
										Score -= Q.mRequirements.mSize;
									}
									if (Remaining[R] == 1)
									{
										Score += Q.mRequirements.mSize;
									}
								}
							}
							else if (!Order.empty() &&
							    mGraph.mTopology.TryGetNode(mNodes[Order.back()])->mPayload.mDefinition->mKind ==
							        EArdaDependencyNodeKind::Native &&
							    mGraph.mTopology.TryGetNode(mNodes[I])->mPayload.mDefinition->mKind ==
							        EArdaDependencyNodeKind::Native)
							{
								Score += double(mGraph.mOptions.mNativeHandoffCost) * 2;
							}
							if (Best == SIZE_MAX || Score > BestScore)
							{
								Best = I;
								BestScore = Score;
							}
						}
					}
					if (Best == SIZE_MAX)
					{
						return;
					}
					Done[Best] = true;
					Order.push_back(Best);
					for (auto J : mNext[Best])
					{
						--Degree[J];
					}
					for (auto R : mUses[Best])
					{
						Seen[R] = true;
						--Remaining[R];
					}
				}
				Evaluate(Order, ShouldSerialize());
			}

			void ImproveIncumbent()
			{
				if (!mbHasBestPlan || mSearchMode != EArdaInductorSearchMode::Bounded)
				{
					return;
				}
				// Spend at most a quarter of the search budget on whole-order neighborhoods.
				const uint64_t Limit = mMaxSearchStates / 4;
				mStates = 1;
				for (uint32_t Pass = 0; Pass < 4 && mStates < Limit; ++Pass)
				{
					bool Improved = false;
					for (size_t Position = 1; Position < mBestOrder.size() && mStates < Limit; ++Position)
					{
						eastl::vector<size_t> Order;
						for (const auto H : mBestOrder)
						{
							Order.push_back(mIndices.at(H.GetIndex()));
						}
						const auto Before = Order[Position - 1], After = Order[Position];
						if (eastl::find(mPred[After].begin(), mPred[After].end(), Before) != mPred[After].end())
						{
							continue;
						}
						eastl::swap(Order[Position - 1], Order[Position]);
						const auto Previous = mBestOrder;
						++mStates;
						Evaluate(Order, ShouldSerialize());
						Improved |= Previous != mBestOrder;
					}
					if (!Improved)
					{
						break;
					}
				}
			}

			void Explore()
			{
				// Iterative Kahn backtracking does not impose a graph-depth or call-stack limit.
				eastl::vector<size_t> Priority, Order, Degree, Cursor(mNodes.size() + 1, 0);
				eastl::vector<bool> Done(mNodes.size(), false);
				for (const auto H : mBestOrder)
				{
					Priority.push_back(mIndices.at(H.GetIndex()));
				}
				if (Priority.empty())
				{
					for (size_t I = 0; I < mNodes.size(); ++I)
					{
						Priority.push_back(I);
					}
				}
				for (const auto& Pred : mPred)
				{
					Degree.push_back(Pred.size());
				}
				const bool Serialize = ShouldSerialize();
				mStates = eastl::max(uint64_t(1), mStates);
				for (;;)
				{
					if (Order.size() == mNodes.size())
					{
						Evaluate(Order, Serialize);
					}
					else
					{
						auto& Next = Cursor[Order.size()];
						while (Next < Priority.size() && (Done[Priority[Next]] || Degree[Priority[Next]]))
						{
							++Next;
						}
						if (Next < Priority.size())
						{
							if (mSearchMode != EArdaInductorSearchMode::Exhaustive && mStates >= mMaxSearchStates)
							{
								mbExhausted = true;
								return;
							}
							const size_t I = Priority[Next++];
							Done[I] = true;
							Order.push_back(I);
							for (const auto N : mNext[I])
							{
								--Degree[N];
							}
							Cursor[Order.size()] = 0;
							++mStates;
							continue;
						}
					}
					if (Order.empty())
					{
						mbComplete = true;
						return;
					}
					const auto Previous = Order.back();
					Order.pop_back();
					Done[Previous] = false;
					for (const auto N : mNext[Previous])
					{
						++Degree[N];
					}
				}
			}

			FArdaRHIStatus Publish(FArdaInductorCompileResult& Result)
			{
				Result.mSearchStatesExamined = mStates;
				Result.mbSearchComplete = mbComplete;
				Result.mbSearchExhausted = mbExhausted;
				if (!mbHasBestPlan)
				{
					if (!mLastPlanFailure && mLastPlanFailure.mCode != EArdaRHIResult::InvalidState)
					{
						return mLastPlanFailure;
					}
					return Error(!mbComplete
					        ? "No VRAM-feasible allocation schedule found within the configured search limit."
					        : "No VRAM-feasible schedule exists for the admitted resource allocation model.");
				}
				Result.mExecutionOrder = mBestOrder;
				Result.mAllocatedBytes = mBestPlan.mTotalBytes;
				uint64_t UniqueBytes = 0;
				for (const auto& Q : mBestPlan.mRequests)
				{
					if (Q.mbUsed && !IsExternalRequest(Q))
					{
						AddOwnedRequestBytes(UniqueBytes, Q, mGraph.mOptions.mFramesInFlight);
					}
				}
				Result.mAliasedBytes = UniqueBytes >= mBestPlan.mOwnedBytes ? UniqueBytes - mBestPlan.mOwnedBytes : 0;
				Result.mMemoryDependencies.clear();
				for (const auto& E : mBestPlan.mAliasEdges)
				{
					Result.mMemoryDependencies.push_back(
					    {mNodes[mIndices.at(E.mProducer)], mNodes[mIndices.at(E.mConsumer)]});
				}
				Result.mAllocationOrder = Result.mExecutionOrder;
				Result.mMemoryPlan = eastl::make_shared<const FArdaMemoryPlan>(eastl::move(mBestPlan));
				return {};
			}
		};

		FArdaRHIStatus OptimizeOrder(const FArdaInductorGraph& Graph,
		    FArdaInductorCompileResult& Result,
		    bool Memory,
		    uint32_t Budget)
		{
			auto& G = FArdaInductorGraphAccess::State(Graph);
			if (auto S = ValidateNodeOrder(G, Result); !S)
			{
				return S;
			}
			FArdaInductorCompileResult Candidate;
			auto Nodes = Result.mExecutionOrder;
			eastl::sort(Nodes.begin(),
			    Nodes.end(),
			    [&](auto A, auto B)
			    {
				    return G.mTopology.TryGetNode(A)->mPayload.mName < G.mTopology.TryGetNode(B)->mPayload.mName;
			    });
			FArdaScheduleSearch Search(G, eastl::move(Nodes), Candidate);
			if (Memory)
			{
				Search.mObjective = EArdaInductorObjective::Memory;
				Search.mMaxSearchStates = Budget;
				Search.mSearchMode = EArdaInductorSearchMode::Bounded;
			}
			if (!Search.mMaxSearchStates)
			{
				return Error("Memory ordering search budget must be positive.");
			}
			if (auto S = Search.Initialize(); !S)
			{
				return S;
			}
			Search.Greedy(false);
			Search.Greedy(true);
			Search.ImproveIncumbent();
			if (Search.mSearchMode != EArdaInductorSearchMode::Greedy)
			{
				Search.Explore();
			}
			if (auto S = Search.Publish(Candidate); !S)
			{
				return S;
			}
			Result.mExecutionOrder = eastl::move(Candidate.mExecutionOrder);
			Result.mSchedulesExamined = Candidate.mSchedulesExamined;
			Result.mSearchStatesExamined = Candidate.mSearchStatesExamined;
			Result.mbSearchComplete = Candidate.mbSearchComplete;
			Result.mbSearchExhausted = Candidate.mbSearchExhausted;
			return {};
		}
	}
}

namespace arda
{
	using namespace inductor_detail;

	FArdaRHIStatus FArdaPlanMemoryRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		auto& G = FArdaInductorGraphAccess::State(Graph);
		if (auto S = ValidateNodeOrder(G, Result); !S)
		{
			return S;
		}
		auto Planned = Result;
		Planned.mWorkspaceResourceIds.clear();
		Planned.mSchedulesExamined = 0;
		FArdaScheduleSearch Search(G, Result.mExecutionOrder, Planned);
		if (auto S = Search.Initialize(); !S)
		{
			return S;
		}
		eastl::vector<size_t> Order;
		Order.reserve(Search.mNodes.size());
		for (size_t I = 0; I < Search.mNodes.size(); ++I)
		{
			Order.push_back(I);
		}
		if (mbAllowSerialization)
		{
			Search.mObjective = EArdaInductorObjective::Memory;
		}
		Search.Evaluate(Order, mbAllowSerialization || Search.ShouldSerialize());
		if (auto S = Search.Publish(Planned); !S)
		{
			return S;
		}
		Planned.mSchedulesExamined = eastl::max(Result.mSchedulesExamined, Planned.mSchedulesExamined);
		Planned.mSearchStatesExamined = Result.mSearchStatesExamined;
		Planned.mbSearchComplete = Result.mbSearchComplete;
		Planned.mbSearchExhausted = Result.mbSearchExhausted;
		Result = eastl::move(Planned);
		return {};
	}

	FArdaRHIStatus FArdaSearchOrderRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		return OptimizeOrder(Graph, Result, false, 0);
	}

	FArdaRHIStatus FArdaMinimizeMemoryRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		return OptimizeOrder(Graph, Result, true, mSearchBudget);
	}

	FArdaRHIStatus FArdaStableOrderRule::Compile(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		const auto& G = FArdaInductorGraphAccess::State(Graph);
		if (auto S = ValidateNodeOrder(G, Result); !S)
		{
			return S;
		}
		auto Remaining = Result.mExecutionOrder;
		eastl::sort(Remaining.begin(),
		    Remaining.end(),
		    [&](auto A, auto B)
		    {
			    return G.mTopology.TryGetNode(A)->mPayload.mName < G.mTopology.TryGetNode(B)->mPayload.mName;
		    });
		eastl::vector<FArdaGraphNodeHandle> Order;
		while (!Remaining.empty())
		{
			auto Ready = eastl::find_if(Remaining.begin(),
			    Remaining.end(),
			    [&](auto N)
			    {
				    for (auto E : G.mTopology.GetIncomingEdges(N))
				    {
					    if (eastl::find(Remaining.begin(), Remaining.end(), G.mTopology.TryGetEdge(E)->mFrom) !=
					        Remaining.end())
					    {
						    return false;
					    }
				    }
				    return true;
			    });
			if (Ready == Remaining.end())
			{
				return Error("Ordering cannot find a ready node.");
			}
			Order.push_back(*Ready);
			Remaining.erase(Ready);
		}
		Result.mExecutionOrder = eastl::move(Order);
		Result.mSchedulesExamined = 1;
		Result.mbSearchComplete = false;
		return {};
	}

	FArdaRHIStatus FArdaInductorOrderingRule::Apply(const FArdaInductorGraph& Graph,
	    FArdaInductorCompileResult& Result) const
	{
		const auto& G = FArdaInductorGraphAccess::State(Graph);
		if (auto S = ValidateNodeOrder(G, Result); !S)
		{
			return S;
		}
		eastl::vector<FArdaInductorOrderingNode> Nodes;
		for (auto H : Result.mExecutionOrder)
		{
			const auto& N = G.mTopology.TryGetNode(H)->mPayload;
			FArdaInductorOrderingNode Item{H.GetIndex(), N.mName, Graph.GetNodeCost(H), {}};
			for (auto E : G.mTopology.GetIncomingEdges(H))
			{
				Item.mDependencies.push_back(G.mTopology.TryGetEdge(E)->mFrom.GetIndex());
			}
			Nodes.push_back(eastl::move(Item));
		}
		eastl::sort(Nodes.begin(),
		    Nodes.end(),
		    [](const auto& A, const auto& B)
		    {
			    return A.mName < B.mName;
		    });
		auto Ordered = Order(Graph, Nodes);
		if (!Ordered)
		{
			return Ordered.mStatus;
		}
		auto Candidate = Result;
		Candidate.mExecutionOrder.clear();
		for (auto Id : Ordered.mValue)
		{
			const auto Found = eastl::find_if(Result.mExecutionOrder.begin(),
			    Result.mExecutionOrder.end(),
			    [&](auto H)
			    {
				    return H.GetIndex() == Id;
			    });
			if (Found == Result.mExecutionOrder.end())
			{
				return Error("Ordering returned an unknown or culled node.");
			}
			Candidate.mExecutionOrder.push_back(*Found);
		}
		if (auto S = ValidateNodeOrder(G, Candidate); !S)
		{
			return S;
		}
		Result.mExecutionOrder = eastl::move(Candidate.mExecutionOrder);
		Result.mSchedulesExamined = 1;
		Result.mbSearchComplete = false;
		return {};
	}
}
