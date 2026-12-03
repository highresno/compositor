#include "render/Renderer.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include <QtDebug>
#include <algorithm>
#include <array>

using Microsoft::WRL::ComPtr;

namespace pe {
namespace {

constexpr UINT kFrameCount = 2;
constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_B8G8R8A8_UNORM;

// Direct3D 12 renderer for the canvas: a flip-model swap chain on the canvas's window. Part 1 clears to the
// surround color; layers, tiles and compute passes are added on top of this device and queue.
class D3D12Renderer final : public Renderer {
public:
    ~D3D12Renderer() override {
        waitForGpu();
        if (fenceEvent_) CloseHandle(fenceEvent_);
    }

    bool initialize(WId window, QSize pixelSize) override {
        UINT factoryFlags = 0;
#ifndef NDEBUG
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
#endif
        if (FAILED(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory_)))) return false;

        // The fastest GPU that supports Direct3D 12 (a discrete card over integrated graphics on laptops).
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory_->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)) !=
                         DXGI_ERROR_NOT_FOUND;
             ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)))) {
                description_ = QString::fromWCharArray(desc.Description);
                break;
            }
        }
        if (!device_) {
            qWarning() << "No Direct3D 12 GPU found";
            return false;
        }

        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device_->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue_)))) return false;

        size_ = QSize(std::max(1, pixelSize.width()), std::max(1, pixelSize.height()));
        DXGI_SWAP_CHAIN_DESC1 swapDesc{};
        swapDesc.Width = UINT(size_.width());
        swapDesc.Height = UINT(size_.height());
        swapDesc.Format = kFormat;
        swapDesc.SampleDesc.Count = 1;
        swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swapDesc.BufferCount = kFrameCount;
        swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        swapDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        const HWND hwnd = reinterpret_cast<HWND>(window);
        ComPtr<IDXGISwapChain1> swapChain;
        if (FAILED(factory_->CreateSwapChainForHwnd(queue_.Get(), hwnd, &swapDesc, nullptr, nullptr, &swapChain))) return false;
        factory_->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        if (FAILED(swapChain.As(&swapChain_))) return false;

        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.NumDescriptors = kFrameCount;
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(device_->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&rtvHeap_)))) return false;
        rtvStride_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

        for (auto& allocator : allocators_)
            if (FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))) return false;
        if (FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[0].Get(), nullptr,
                                              IID_PPV_ARGS(&commandList_))))
            return false;
        commandList_->Close();

        if (FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) return false;
        fenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fenceEvent_) return false;

        createTargets();
        return true;
    }

    void resize(QSize pixelSize) override {
        const QSize size(std::max(1, pixelSize.width()), std::max(1, pixelSize.height()));
        if (!swapChain_ || size == size_) return;
        waitForGpu();
        for (auto& target : targets_) target.Reset();
        if (FAILED(swapChain_->ResizeBuffers(kFrameCount, UINT(size.width()), UINT(size.height()), kFormat, 0))) {
            qWarning() << "Swap chain resize failed";
            return;
        }
        size_ = size;
        createTargets();
    }

    void render(const CanvasFrame& frame) override {
        if (!swapChain_) return;
        const UINT index = swapChain_->GetCurrentBackBufferIndex();
        waitForFrame(index);

        allocators_[index]->Reset();
        commandList_->Reset(allocators_[index].Get(), nullptr);

        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = targets_[index].Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        commandList_->ResourceBarrier(1, &barrier);

        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += SIZE_T(index) * rtvStride_;
        const std::array<float, 4> clear = {float(frame.surround.redF()), float(frame.surround.greenF()),
                                            float(frame.surround.blueF()), 1.0f};
        commandList_->ClearRenderTargetView(rtv, clear.data(), 0, nullptr);

        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        commandList_->ResourceBarrier(1, &barrier);
        commandList_->Close();

        ID3D12CommandList* lists[] = {commandList_.Get()};
        queue_->ExecuteCommandLists(1, lists);
        swapChain_->Present(1, 0);

        frameFence_[index] = ++fenceValue_;
        queue_->Signal(fence_.Get(), fenceValue_);
    }

    QString description() const override { return QStringLiteral("Direct3D 12 · ") + description_; }

private:
    void createTargets() {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
        for (UINT i = 0; i < kFrameCount; ++i) {
            swapChain_->GetBuffer(i, IID_PPV_ARGS(&targets_[i]));
            device_->CreateRenderTargetView(targets_[i].Get(), nullptr, rtv);
            rtv.ptr += rtvStride_;
            frameFence_[i] = 0;
        }
    }

    void waitForFrame(UINT index) {
        if (fence_ && fence_->GetCompletedValue() < frameFence_[index]) {
            fence_->SetEventOnCompletion(frameFence_[index], fenceEvent_);
            WaitForSingleObject(fenceEvent_, INFINITE);
        }
    }

    void waitForGpu() {
        if (!queue_ || !fence_ || !fenceEvent_) return;
        queue_->Signal(fence_.Get(), ++fenceValue_);
        fence_->SetEventOnCompletion(fenceValue_, fenceEvent_);
        WaitForSingleObject(fenceEvent_, INFINITE);
    }

    ComPtr<IDXGIFactory6> factory_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<IDXGISwapChain3> swapChain_;
    ComPtr<ID3D12DescriptorHeap> rtvHeap_;
    UINT rtvStride_ = 0;
    std::array<ComPtr<ID3D12Resource>, kFrameCount> targets_;
    std::array<ComPtr<ID3D12CommandAllocator>, kFrameCount> allocators_;
    ComPtr<ID3D12GraphicsCommandList> commandList_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE fenceEvent_ = nullptr;
    UINT64 fenceValue_ = 0;
    std::array<UINT64, kFrameCount> frameFence_{};
    QSize size_;
    QString description_;
};

} // namespace

std::unique_ptr<Renderer> createNativeRenderer() { return std::make_unique<D3D12Renderer>(); }

} // namespace pe
