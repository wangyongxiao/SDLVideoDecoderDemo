#pragma once

#include <Windows.h>
#include <SDL3/SDL.h>
#include <mutex>
#include <atomic>
#include <thread>
#include <queue>
#include <functional>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>
}

// 视频编码类型
enum class VideoCodecType {
    H264,
    H265,
    VP9
};

// 硬件加速类型
enum class HWAccelType {
    None,       // 软件解码
    Auto,       // 自动选择最佳硬件解码器
    D3D11VA,    // Direct3D 11 Video Acceleration (Windows 推荐)
    DXVA2,      // DirectX Video Acceleration 2
    CUDA,       // NVIDIA CUDA
    QSV         // Intel Quick Sync Video
};

// 视频解码渲染类（支持硬件解码）
class VideoDecoder {
public:
    VideoDecoder();
    ~VideoDecoder();

    // 初始化解码器和渲染器
    // hwnd: 目标窗口句柄
    // codecType: 视频编码类型
    // hwAccel: 硬件加速类型 (默认自动选择)
    // width, height: 视频分辨率（可选）
    bool Initialize(HWND hwnd, VideoCodecType codecType, 
                    HWAccelType hwAccel = HWAccelType::Auto,
                    int width = 0, int height = 0);

    // 关闭并释放资源
    void Shutdown();

    // 输入ES流数据进行解码和渲染
    // data: ES流数据指针
    // size: 数据长度
    // 返回: 成功解码的帧数
    int DecodeAndRender(const uint8_t* data, size_t size);

    // 检查是否已初始化
    bool IsInitialized() const { return m_initialized.load(); }

    // 检查是否使用硬件解码
    bool IsHardwareAccelerated() const { return m_hwAccelEnabled; }

    // 获取当前使用的硬件加速类型名称
    std::string GetHWAccelName() const;

    // 设置渲染回调（可选）
    void SetRenderCallback(std::function<void(int, int)> callback) { m_renderCallback = callback; }

private:
    // 初始化FFmpeg解码器
    bool InitDecoder(VideoCodecType codecType, HWAccelType hwAccel);
    
    // 初始化硬件加速
    bool InitHWAccel(AVCodecID codecId, HWAccelType hwAccel);
    
    // 查找支持硬件加速的解码器配置
    static enum AVPixelFormat GetHWFormat(AVCodecContext* ctx, const enum AVPixelFormat* pix_fmts);
    
    // 初始化SDL渲染器
    bool InitSDLRenderer(HWND hwnd);
    
    // 渲染解码后的帧
    void RenderFrame(AVFrame* frame);
    
    // 将硬件帧转换为软件帧
    bool TransferHWFrame(AVFrame* hwFrame, AVFrame* swFrame);
    
    // 清理资源
    void Cleanup();
    
    // 获取硬件设备类型
    static AVHWDeviceType GetAVHWDeviceType(HWAccelType hwAccel);

    // FFmpeg 组件
    const AVCodec* m_codec = nullptr;
    AVCodecContext* m_codecContext = nullptr;
    AVCodecParserContext* m_parserContext = nullptr;
    AVFrame* m_frame = nullptr;
    AVFrame* m_swFrame = nullptr;  // 用于硬件解码时的软件帧
    AVPacket* m_packet = nullptr;
    SwsContext* m_swsContext = nullptr;
    
    // 硬件加速
    AVBufferRef* m_hwDeviceCtx = nullptr;
    AVHWDeviceType m_hwDeviceType = AV_HWDEVICE_TYPE_NONE;
    AVPixelFormat m_hwPixFmt = AV_PIX_FMT_NONE;
    bool m_hwAccelEnabled = false;

    // SDL 组件
    SDL_Window* m_window = nullptr;
    SDL_Renderer* m_renderer = nullptr;
    SDL_Texture* m_texture = nullptr;

    // 状态
    std::atomic<bool> m_initialized{ false };
    int m_width = 0;
    int m_height = 0;
    VideoCodecType m_codecType = VideoCodecType::H264;
    HWAccelType m_hwAccelType = HWAccelType::None;
    int m_lastPixelFormat = -1;  // 跟踪像素格式变化，用于重新创建纹理

    // 同步
    std::mutex m_mutex;
    
    // 回调
    std::function<void(int, int)> m_renderCallback;
    
    // 静态成员用于回调
    static VideoDecoder* s_currentInstance;
};
/*


*/