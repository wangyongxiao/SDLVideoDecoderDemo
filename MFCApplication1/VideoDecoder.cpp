#include "pch.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/hwcontext.h>
#include <libswscale/swscale.h>
}

#include <vector>
#include "VideoDecoder.h"

#pragma comment(lib, "avcodec.lib")
#pragma comment(lib, "avutil.lib")
#pragma comment(lib, "swscale.lib")

// 静态成员初始化
VideoDecoder* VideoDecoder::s_currentInstance = nullptr;

VideoDecoder::VideoDecoder() {
}

VideoDecoder::~VideoDecoder() {
    Shutdown();
}

AVHWDeviceType VideoDecoder::GetAVHWDeviceType(HWAccelType hwAccel) {
    switch (hwAccel) {
    case HWAccelType::D3D11VA:
        return AV_HWDEVICE_TYPE_D3D11VA;
    case HWAccelType::DXVA2:
        return AV_HWDEVICE_TYPE_DXVA2;
    case HWAccelType::CUDA:
        return AV_HWDEVICE_TYPE_CUDA;
    case HWAccelType::QSV:
        return AV_HWDEVICE_TYPE_QSV;
    default:
        return AV_HWDEVICE_TYPE_NONE;
    }
}

std::string VideoDecoder::GetHWAccelName() const {
    if (!m_hwAccelEnabled) {
        return "Software";
    }
    switch (m_hwAccelType) {
    case HWAccelType::D3D11VA: return "D3D11VA";
    case HWAccelType::DXVA2: return "DXVA2";
    case HWAccelType::CUDA: return "CUDA";
    case HWAccelType::QSV: return "QSV";
    default: return "Unknown";
    }
}

// 硬件像素格式回调
AVPixelFormat VideoDecoder::GetHWFormat(AVCodecContext* ctx, const AVPixelFormat* pix_fmts) {
    if (s_currentInstance == nullptr) {
        return AV_PIX_FMT_NONE;
    }
    
    for (const AVPixelFormat* p = pix_fmts; *p != AV_PIX_FMT_NONE; p++) {
        if (*p == s_currentInstance->m_hwPixFmt) {
            return *p;
        }
    }
    
    // 硬件格式不可用，回退到软件解码
    return pix_fmts[0];
}

bool VideoDecoder::Initialize(HWND hwnd, VideoCodecType codecType, 
                               HWAccelType hwAccel, int width, int height) {
    std::lock_guard<std::mutex> lock(m_mutex);
    
    if (m_initialized.load()) {
        return true;
    }

    m_width = width;
    m_height = height;
    m_codecType = codecType;
    m_hwAccelType = hwAccel;
    s_currentInstance = this;

    // 初始化SDL（只初始化视频子系统）
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            SDL_Log("SDL_Init failed: %s", SDL_GetError());
            return false;
        }
    }

    // 初始化FFmpeg解码器（含硬件加速）
    if (!InitDecoder(codecType, hwAccel)) {
        Cleanup();
        return false;
    }

    // 初始化SDL渲染器
    if (!InitSDLRenderer(hwnd)) {
        Cleanup();
        return false;
    }

    m_initialized.store(true);
    return true;
}

bool VideoDecoder::InitHWAccel(AVCodecID codecId, HWAccelType hwAccel) {
    // 确定要尝试的硬件加速类型列表
    std::vector<HWAccelType> hwAccelTypes;
    
    if (hwAccel == HWAccelType::Auto) {
        // 自动模式：按优先级尝试所有可用的硬件加速器
        hwAccelTypes = { HWAccelType::D3D11VA, HWAccelType::CUDA, HWAccelType::QSV, HWAccelType::DXVA2 };
    } else if (hwAccel != HWAccelType::None) {
        hwAccelTypes = { hwAccel };
    } else {
        return false; // 不需要硬件加速
    }
    
    for (HWAccelType type : hwAccelTypes) {
        AVHWDeviceType deviceType = GetAVHWDeviceType(type);
        if (deviceType == AV_HWDEVICE_TYPE_NONE) {
            continue;
        }
        
        // 检查解码器是否支持此硬件加速
        bool supported = false;
        for (int i = 0; ; i++) {
            const AVCodecHWConfig* config = avcodec_get_hw_config(m_codec, i);
            if (!config) {
                break;
            }
            if (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX &&
                config->device_type == deviceType) {
                m_hwPixFmt = config->pix_fmt;
                supported = true;
                break;
            }
        }
        
        if (!supported) {
            continue;
        }
        
        // 创建硬件设备上下文
        if (av_hwdevice_ctx_create(&m_hwDeviceCtx, deviceType, nullptr, nullptr, 0) >= 0) {
            m_hwDeviceType = deviceType;
            m_hwAccelType = type;
            m_hwAccelEnabled = true;
            return true;
        }
    }
    
    return false;
}

bool VideoDecoder::InitDecoder(VideoCodecType codecType, HWAccelType hwAccel) {
    // 选择解码器
    AVCodecID codecId;
    switch (codecType) {
    case VideoCodecType::H264:
        codecId = AV_CODEC_ID_H264;
        break;
    case VideoCodecType::H265:
        codecId = AV_CODEC_ID_HEVC;
        break;
    case VideoCodecType::VP9:
        codecId = AV_CODEC_ID_VP9;
        break;
    default:
        return false;
    }

    m_codec = avcodec_find_decoder(codecId);
    if (!m_codec) {
        return false;
    }

    // 创建解析器上下文
    m_parserContext = av_parser_init(codecId);
    if (!m_parserContext) {
        return false;
    }

    // 创建编解码器上下文
    m_codecContext = avcodec_alloc_context3(m_codec);
    if (!m_codecContext) {
        return false;
    }

    // 尝试初始化硬件加速
    if (hwAccel != HWAccelType::None) {
        if (InitHWAccel(codecId, hwAccel)) {
            m_codecContext->hw_device_ctx = av_buffer_ref(m_hwDeviceCtx);
            m_codecContext->get_format = GetHWFormat;
        }
    }

    // 设置解码器参数
    if (m_width > 0 && m_height > 0) {
        m_codecContext->width = m_width;
        m_codecContext->height = m_height;
    }

    // 启用多线程解码（软件解码时有效）
    if (!m_hwAccelEnabled) {
        m_codecContext->thread_count = 4;
        m_codecContext->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    }

    // 打开解码器
    if (avcodec_open2(m_codecContext, m_codec, nullptr) < 0) {
        return false;
    }

    // 分配帧和包
    m_frame = av_frame_alloc();
    m_swFrame = av_frame_alloc();  // 用于硬件解码时的转换
    m_packet = av_packet_alloc();
    if (!m_frame || !m_swFrame || !m_packet) {
        return false;
    }

    return true;
}

bool VideoDecoder::InitSDLRenderer(HWND hwnd) {
    // 使用属性创建从现有窗口句柄嵌入的SDL窗口
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_WINDOW_CREATE_WIN32_HWND_POINTER, hwnd);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, true);
    
    m_window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    
    if (!m_window) {
        SDL_Log("SDL_CreateWindowWithProperties failed: %s", SDL_GetError());
        return false;
    }

    // 创建渲染器
    m_renderer = SDL_CreateRenderer(m_window, nullptr);
    if (!m_renderer) {
        SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError());
        return false;
    }

    return true;
}

bool VideoDecoder::TransferHWFrame(AVFrame* hwFrame, AVFrame* swFrame) {
    if (hwFrame->format != m_hwPixFmt) {
        // 不是硬件帧，直接使用
        return false;
    }
    
    // 从GPU传输到CPU
    if (av_hwframe_transfer_data(swFrame, hwFrame, 0) < 0) {
        return false;
    }
    
    swFrame->pts = hwFrame->pts;
    return true;
}

int VideoDecoder::DecodeAndRender(const uint8_t* data, size_t size) {
    if (!m_initialized.load() || !data || size == 0) {
        return 0;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    
    int framesDecoded = 0;
    const uint8_t* dataPtr = data;
    int dataSize = static_cast<int>(size);

    while (dataSize > 0) {
        // 解析数据
        int ret = av_parser_parse2(m_parserContext, m_codecContext,
            &m_packet->data, &m_packet->size,
            dataPtr, dataSize,
            AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);

        if (ret < 0) {
            break;
        }

        dataPtr += ret;
        dataSize -= ret;

        if (m_packet->size > 0) {
            // 发送包到解码器
            ret = avcodec_send_packet(m_codecContext, m_packet);
            if (ret < 0) {
                continue;
            }

            // 接收解码后的帧
            while (ret >= 0) {
                ret = avcodec_receive_frame(m_codecContext, m_frame);
                if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
                    break;
                }
                if (ret < 0) {
                    break;
                }

                AVFrame* frameToRender = m_frame;
                
                // 如果是硬件帧，需要转换到软件帧
                if (m_hwAccelEnabled && m_frame->format == m_hwPixFmt) {
                    if (TransferHWFrame(m_frame, m_swFrame)) {
                        frameToRender = m_swFrame;
                    }
                }

                // 更新尺寸或像素格式变化时重新创建纹理
                if (m_width != frameToRender->width || 
                    m_height != frameToRender->height ||
                    m_lastPixelFormat != frameToRender->format) {
                    
                    m_width = frameToRender->width;
                    m_height = frameToRender->height;
                    m_lastPixelFormat = frameToRender->format;

                    // 重新创建纹理
                    if (m_texture) {
                        SDL_DestroyTexture(m_texture);
                        m_texture = nullptr;
                    }
                    
                    // 清理旧的swscale上下文
                    if (m_swsContext) {
                        sws_freeContext(m_swsContext);
                        m_swsContext = nullptr;
                    }
                }

                // 渲染帧
                RenderFrame(frameToRender);
                framesDecoded++;

                av_frame_unref(m_frame);
                av_frame_unref(m_swFrame);
            }
        }
    }

    return framesDecoded;
}

void VideoDecoder::RenderFrame(AVFrame* frame) {
    if (!frame || !m_renderer) {
        return;
    }

    // 根据帧的像素格式选择正确的SDL纹理格式
    SDL_PixelFormat sdlFormat = SDL_PIXELFORMAT_IYUV;  // 默认 YUV420P
    
    if (frame->format == AV_PIX_FMT_NV12) {
        sdlFormat = SDL_PIXELFORMAT_NV12;
    } else if (frame->format == AV_PIX_FMT_NV21) {
        sdlFormat = SDL_PIXELFORMAT_NV21;
    } else if (frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUVJ420P) {
        sdlFormat = SDL_PIXELFORMAT_IYUV;
    }
    
    // 创建或更新纹理（需要匹配正确的像素格式）
    if (!m_texture) {
        m_texture = SDL_CreateTexture(m_renderer,
            sdlFormat,
            SDL_TEXTUREACCESS_STREAMING,
            frame->width, frame->height);
        if (!m_texture) {
            SDL_Log("SDL_CreateTexture failed: %s", SDL_GetError());
            return;
        }
    }

    // 根据像素格式更新纹理
    if (frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUVJ420P) {
        // YUV420P格式
        SDL_UpdateYUVTexture(m_texture, nullptr,
            frame->data[0], frame->linesize[0],
            frame->data[1], frame->linesize[1],
            frame->data[2], frame->linesize[2]);
    } else if (frame->format == AV_PIX_FMT_NV12 || frame->format == AV_PIX_FMT_NV21) {
        // NV12/NV21格式（D3D11VA 硬件解码输出）
        SDL_UpdateNVTexture(m_texture, nullptr,
            frame->data[0], frame->linesize[0],
            frame->data[1], frame->linesize[1]);
    } else {
        // 其他格式，使用swscale转换
        if (!m_swsContext) {
            m_swsContext = sws_getContext(
                frame->width, frame->height, (AVPixelFormat)frame->format,
                frame->width, frame->height, AV_PIX_FMT_YUV420P,
                SWS_BILINEAR, nullptr, nullptr, nullptr);
        }
        
        if (m_swsContext) {
            // 分配临时缓冲区
            uint8_t* yuvData[4];
            int yuvLinesize[4];
            av_image_alloc(yuvData, yuvLinesize, frame->width, frame->height, AV_PIX_FMT_YUV420P, 1);
            
            sws_scale(m_swsContext, frame->data, frame->linesize, 0, frame->height,
                      yuvData, yuvLinesize);
            
            SDL_UpdateYUVTexture(m_texture, nullptr,
                yuvData[0], yuvLinesize[0],
                yuvData[1], yuvLinesize[1],
                yuvData[2], yuvLinesize[2]);
            
            av_freep(&yuvData[0]);
        }
    }

    SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 255);  // 清屏为黑色
	SDL_RenderClear(m_renderer);                       // 清除渲染目标, 准备渲染新帧
	SDL_RenderTexture(m_renderer, m_texture, nullptr, nullptr); // 全屏渲染
	SDL_RenderPresent(m_renderer);                    // 显示渲染结果

    if (m_renderCallback) {
        m_renderCallback(frame->width, frame->height);
    }
}

void VideoDecoder::Shutdown() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_initialized.store(false);
    s_currentInstance = nullptr;
    Cleanup();
}

void VideoDecoder::Cleanup() {
    // 清理SDL资源
    if (m_texture) {
        SDL_DestroyTexture(m_texture);
        m_texture = nullptr;
    }
    if (m_renderer) {
        SDL_DestroyRenderer(m_renderer);
        m_renderer = nullptr;
    }
    if (m_window) {
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
    }

    // 清理FFmpeg资源
    if (m_swsContext) {
        sws_freeContext(m_swsContext);
        m_swsContext = nullptr;
    }
    if (m_frame) {
        av_frame_free(&m_frame);
    }
    if (m_swFrame) {
        av_frame_free(&m_swFrame);
    }
    if (m_packet) {
        av_packet_free(&m_packet);
    }
    if (m_codecContext) {
        avcodec_free_context(&m_codecContext);
    }
    if (m_parserContext) {
        av_parser_close(m_parserContext);
        m_parserContext = nullptr;
    }
    if (m_hwDeviceCtx) {
        av_buffer_unref(&m_hwDeviceCtx);
    }
    
    m_hwAccelEnabled = false;
    m_hwDeviceType = AV_HWDEVICE_TYPE_NONE;
    m_hwPixFmt = AV_PIX_FMT_NONE;
}
