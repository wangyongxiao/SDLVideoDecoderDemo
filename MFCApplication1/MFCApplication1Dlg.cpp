// MFCApplication1Dlg.cpp: 实现文件
//

#include "pch.h"
#include "framework.h"
#include "MFCApplication1.h"
#include "MFCApplication1Dlg.h"
#include "afxdialogex.h"
#define SDL_MAIN_USE_CALLBACKS 1
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <fstream>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
}

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

#define IDC_VIDEO_PANEL    1001

// 用于应用程序"关于"菜单项的 CAboutDlg 对话框

class CAboutDlg : public CDialogEx
{
public:
	CAboutDlg();

	// 对话框数据
#ifdef AFX_DESIGN_TIME
	enum { IDD = IDD_ABOUTBOX };
#endif

protected:
	virtual void DoDataExchange(CDataExchange* pDX);    // DDX/DDV 支持

	// 实现
protected:
	DECLARE_MESSAGE_MAP()
};

CAboutDlg::CAboutDlg() : CDialogEx(IDD_ABOUTBOX)
{
}

void CAboutDlg::DoDataExchange(CDataExchange* pDX)
{
	CDialogEx::DoDataExchange(pDX);
}

BEGIN_MESSAGE_MAP(CAboutDlg, CDialogEx)
END_MESSAGE_MAP()


// CMFCApplication1Dlg 对话框

CMFCApplication1Dlg::CMFCApplication1Dlg(CWnd* pParent /*=nullptr*/)
	: CDialogEx(IDD_MFCAPPLICATION1_DIALOG, pParent)
{
	m_hIcon = AfxGetApp()->LoadIcon(IDR_MAINFRAME);
}

CMFCApplication1Dlg::~CMFCApplication1Dlg()
{
	// 确保线程停止
	m_stopDecoding.store(true);
	if (m_decodeThread.joinable()) {
		m_decodeThread.join();
	}
}

void CMFCApplication1Dlg::DoDataExchange(CDataExchange* pDX)
{
	CDialogEx::DoDataExchange(pDX);
}

BEGIN_MESSAGE_MAP(CMFCApplication1Dlg, CDialogEx)
	ON_WM_SYSCOMMAND()
	ON_WM_PAINT()
	ON_WM_QUERYDRAGICON()
	ON_WM_DESTROY()
	ON_WM_SIZE()
END_MESSAGE_MAP()

static SDL_Window* window = NULL;
static SDL_Renderer* renderer = NULL;
static SDL_Camera* camera = NULL;
static SDL_Texture* texture = NULL;

// 解码线程函数 - 使用FFmpeg进行分帧
// loop: 是否循环播放文件
void CMFCApplication1Dlg::DecodeThreadProc(bool loop)
{
	//const char* filePath = "D:\\Users\\Lenovo\\source\\repos\\MFCApplication1\\x64\\Debug\\1m.bin";
	//const char* filePath = "./test1.h264";
	const char* filePath = "1m.bin";

	// 打开文件
	std::ifstream file(filePath, std::ios::binary | std::ios::ate);
	if (!file.is_open()) {
		SDL_Log("无法打开文件: %s", filePath);
		return;
	}

	// 获取文件大小
	std::streamsize fileSize = file.tellg();
	file.seekg(0, std::ios::beg);

	SDL_Log("文件大小: %lld 字节", static_cast<long long>(fileSize));

	// 读取整个文件到缓冲区
	std::vector<uint8_t> buffer(static_cast<size_t>(fileSize));
	if (!file.read(reinterpret_cast<char*>(buffer.data()), fileSize)) {
		SDL_Log("读取文件失败");
		return;
	}
	file.close();

	// 使用FFmpeg解析器进行分帧
	const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_H264);
	if (!codec) {
		SDL_Log("找不到H264解码器");
		return;
	}

	int loopCount = 0;

	do {
		loopCount++;
		SDL_Log("开始播放第 %d 次...", loopCount);

		AVCodecParserContext* parser = av_parser_init(codec->id);
		if (!parser) {
			SDL_Log("无法初始化解析器");
			return;
		}

		AVCodecContext* parserCodecCtx = avcodec_alloc_context3(codec);
		if (!parserCodecCtx) {
			SDL_Log("无法分配解析器上下文");
			av_parser_close(parser);
			return;
		}

		AVPacket* pkt = av_packet_alloc();
		if (!pkt) {
			SDL_Log("无法分配数据包");
			avcodec_free_context(&parserCodecCtx);
			av_parser_close(parser);
			return;
		}

		const uint8_t* dataPtr = buffer.data();
		size_t dataSize = buffer.size();
		int totalFrames = 0;

		SDL_Log("开始使用FFmpeg分帧解码...");

		while (dataSize > 0 && !m_stopDecoding.load()) {
			// 使用av_parser_parse2进行分帧
			int ret = av_parser_parse2(parser, parserCodecCtx,
				&pkt->data, &pkt->size,
				dataPtr, static_cast<int>(dataSize),
				AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);

			if (ret < 0) {
				SDL_Log("解析错误");
				break;
			}

			// 更新指针和大小
			dataPtr += ret;
			dataSize -= ret;

			// 如果解析出完整的一帧
			if (pkt->size > 0) {
				// 送入解码器进行解码和渲染
				int framesDecoded = m_videoDecoder.DecodeAndRender(pkt->data, pkt->size);

				if (framesDecoded > 0) {
					totalFrames += framesDecoded;

					// 控制播放速度（约30fps，每帧约33ms）
					std::this_thread::sleep_for(std::chrono::milliseconds(33));
				}
			}
		}

		// 刷新解析器缓冲区中的剩余数据
		int ret = av_parser_parse2(parser, parserCodecCtx,
			&pkt->data, &pkt->size,
			nullptr, 0,
			AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);

		if (pkt->size > 0 && !m_stopDecoding.load()) {
			int framesDecoded = m_videoDecoder.DecodeAndRender(pkt->data, pkt->size);
			totalFrames += framesDecoded;
		}

		// 清理本次循环的资源
		av_packet_free(&pkt);
		avcodec_free_context(&parserCodecCtx);
		av_parser_close(parser);

		SDL_Log("第 %d 次播放完成，共解码 %d 帧", loopCount, totalFrames);

	} while (loop && !m_stopDecoding.load());

	SDL_Log("解码线程结束，共循环 %d 次", loopCount);
}


// CMFCApplication1Dlg 消息处理程序

BOOL CMFCApplication1Dlg::OnInitDialog()
{
	CDialogEx::OnInitDialog();

	// 将"关于..."菜单项添加到系统菜单中。
	ASSERT((IDM_ABOUTBOX & 0xFFF0) == IDM_ABOUTBOX);
	ASSERT(IDM_ABOUTBOX < 0xF000);

	CMenu* pSysMenu = GetSystemMenu(FALSE);
	if (pSysMenu != nullptr)
	{
		BOOL bNameValid;
		CString strAboutMenu;
		bNameValid = strAboutMenu.LoadString(IDS_ABOUTBOX);
		ASSERT(bNameValid);
		if (!strAboutMenu.IsEmpty())
		{
			pSysMenu->AppendMenu(MF_SEPARATOR);
			pSysMenu->AppendMenu(MF_STRING, IDM_ABOUTBOX, strAboutMenu);
		}
	}

	SetIcon(m_hIcon, TRUE);
	SetIcon(m_hIcon, FALSE);

	// 创建一个子窗口用于视频渲染
	CRect clientRect;
	GetClientRect(&clientRect);
	
	// 留出底部区域给按钮
	CRect videoRect = clientRect;
	videoRect.DeflateRect(7, 7, 7, 40);  // 左、上、右、下边距
	
	// 动态创建一个静态控件作为视频渲染区域
	m_videoPanel.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_BLACKFRAME, 
		videoRect, this, IDC_VIDEO_PANEL);
	
	// 使用视频面板的句柄初始化解码器
	HWND hwndVideoPanel = m_videoPanel.GetSafeHwnd();
	if (m_videoDecoder.Initialize(hwndVideoPanel, VideoCodecType::H264, HWAccelType::Auto)) {
		SDL_Log("视频解码器初始化成功，硬件加速: %s",
			m_videoDecoder.IsHardwareAccelerated() ? m_videoDecoder.GetHWAccelName().c_str() : "无");

		m_stopDecoding.store(false);
		m_decodeThread = std::thread(&CMFCApplication1Dlg::DecodeThreadProc, this, true);
	}
	else {
		SDL_Log("视频解码器初始化失败");
	}

	return TRUE;
}

void CMFCApplication1Dlg::OnDestroy()
{
	// 停止解码线程
	m_stopDecoding.store(true);
	if (m_decodeThread.joinable()) {
		m_decodeThread.join();
	}

	// 关闭解码器
	m_videoDecoder.Shutdown();

	CDialogEx::OnDestroy();
}

void CMFCApplication1Dlg::OnSysCommand(UINT nID, LPARAM lParam)
{
	if ((nID & 0xFFF0) == IDM_ABOUTBOX)
	{
		CAboutDlg dlgAbout;
		dlgAbout.DoModal();
	}
	else
	{
		CDialogEx::OnSysCommand(nID, lParam);
	}
}

void CMFCApplication1Dlg::OnPaint()
{
	if (IsIconic())
	{
		CPaintDC dc(this);
		SendMessage(WM_ICONERASEBKGND, reinterpret_cast<WPARAM>(dc.GetSafeHdc()), 0);

		int cxIcon = GetSystemMetrics(SM_CXICON);
		int cyIcon = GetSystemMetrics(SM_CYICON);
		CRect rect;
		GetClientRect(&rect);
		int x = (rect.Width() - cxIcon + 1) / 2;
		int y = (rect.Height() - cyIcon + 1) / 2;

		dc.DrawIcon(x, y, m_hIcon);
	}
	else
	{
		CDialogEx::OnPaint();
	}
}

HCURSOR CMFCApplication1Dlg::OnQueryDragIcon()
{
	return static_cast<HCURSOR>(m_hIcon);
}

void CMFCApplication1Dlg::OnSize(UINT nType, int cx, int cy)
{
	CDialogEx::OnSize(nType, cx, cy);

	// 调整视频面板大小
	if (m_videoPanel.GetSafeHwnd() != nullptr)
	{
		m_videoPanel.SetWindowPos(nullptr, 7, 7, cx - 14, cy - 47, SWP_NOZORDER);
	}
}