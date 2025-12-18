// MFCApplication1Dlg.h: 头文件
//

#pragma once

#include "VideoDecoder.h"
#include <thread>
#include <atomic>

// CMFCApplication1Dlg 对话框
class CMFCApplication1Dlg : public CDialogEx
{
	VideoDecoder m_videoDecoder;
	std::thread m_decodeThread;
	std::atomic<bool> m_stopDecoding{ false };

	// 解码线程函数
	// loop: 是否循环播放文件
	void DecodeThreadProc(bool loop);

	CStatic m_videoPanel; // 添加视频面板控件

// 构造
public:
	CMFCApplication1Dlg(CWnd* pParent = nullptr);	// 标准构造函数
	virtual ~CMFCApplication1Dlg();

// 对话框数据
#ifdef AFX_DESIGN_TIME
	enum { IDD = IDD_MFCAPPLICATION1_DIALOG };
#endif

	protected:
	virtual void DoDataExchange(CDataExchange* pDX);	// DDX/DDV 支持


// 实现
protected:
	HICON m_hIcon;

	// 生成的消息映射函数
	virtual BOOL OnInitDialog();
	afx_msg void OnSysCommand(UINT nID, LPARAM lParam);
	afx_msg void OnPaint();
	afx_msg HCURSOR OnQueryDragIcon();
	afx_msg void OnDestroy();
	afx_msg void OnSize(UINT nType, int cx, int cy); // 添加 OnSize 消息处理声明
	DECLARE_MESSAGE_MAP()
};
