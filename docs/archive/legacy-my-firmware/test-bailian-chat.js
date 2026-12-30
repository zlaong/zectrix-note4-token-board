#!/usr/bin/env node

/**
 * 测试百炼 LLM 流式聊天接口
 * 用途：验证 ESP32 固件对接百炼的完整流程
 * 
 * 使用：node test-bailian-chat.js "你的问题"
 */

const https = require('https');

// 配置
const CONFIG = {
  host: 'dk-ai.dkzsxt.com',
  path: '/v1/chat/completions',
  headers: {
    'Content-Type': 'application/json'
    // 如果需要认证，取消下面这行注释并填入 token
    // 'Authorization': 'Bearer YOUR_TOKEN_HERE'
  }
};

async function testBailianChat(userMessage) {
  const requestBody = {
    model: 'qwen-plus',
    messages: [
      {
        role: 'system',
        content: '你是 ZECTRIX Note 4 设备上的语音助手，请用简洁友好的方式回答用户问题。回答控制在 50 字以内。'
      },
      {
        role: 'user',
        content: userMessage
      }
    ],
    stream: true,
    temperature: 0.7,
    response_language: 'zh',
    session_id: `test-${Date.now()}`,
    project_id: 'zectrix_voice_assistant'
  };

  console.log('📤 发送请求到百炼 LLM...');
  console.log('问题:', userMessage);
  console.log('');

  return new Promise((resolve, reject) => {
    const req = https.request({
      hostname: CONFIG.host,
      port: 443,
      path: CONFIG.path,
      method: 'POST',
      headers: {
        ...CONFIG.headers,
        'Content-Length': Buffer.byteLength(JSON.stringify(requestBody))
      }
    }, (res) => {
      console.log('📥 状态码:', res.statusCode);
      console.log('');

      if (res.statusCode !== 200) {
        let errorData = '';
        res.on('data', chunk => errorData += chunk);
        res.on('end', () => {
          console.error('❌ 错误:', errorData);
          reject(new Error(`HTTP ${res.statusCode}: ${errorData}`));
        });
        return;
      }

      console.log('💬 AI 回复（流式）:');
      console.log('─────────────────');

      let buffer = '';
      let fullResponse = '';

      res.on('data', (chunk) => {
        buffer += chunk.toString();
        const lines = buffer.split('\n');
        buffer = lines.pop(); // 保留不完整的行

        for (const line of lines) {
          if (line.startsWith('data: ')) {
            const data = line.slice(6).trim();
            if (data === '[DONE]') {
              console.log('');
              console.log('─────────────────');
              console.log('✅ 完整回复:', fullResponse);
              console.log('');
              resolve(fullResponse);
              return;
            }

            try {
              const json = JSON.parse(data);
              const content = json.choices?.[0]?.delta?.content || '';
              if (content) {
                process.stdout.write(content);
                fullResponse += content;
              }
            } catch (err) {
              // SSE 事件可能不是 JSON，跳过
            }
          }
        }
      });

      res.on('end', () => {
        if (fullResponse) {
          console.log('');
          console.log('─────────────────');
          console.log('✅ 完整回复:', fullResponse);
        }
        resolve(fullResponse);
      });

      res.on('error', reject);
    });

    req.on('error', reject);
    req.write(JSON.stringify(requestBody));
    req.end();
  });
}

// 主入口
const userMessage = process.argv[2] || '你好，请介绍一下自己';

console.log('🚀 ZECTRIX Note 4 - 百炼 LLM 测试');
console.log('══════════════════════════════════');
console.log('');

testBailianChat(userMessage)
  .then(() => {
    console.log('🎉 测试完成！');
    console.log('');
    console.log('📋 ESP32 实现要点：');
    console.log('  1. HTTP POST 到', CONFIG.host + CONFIG.path);
    console.log('  2. Content-Type: application/json');
    console.log('  3. 解析 SSE 事件流（data: 开头的行）');
    console.log('  4. 提取 choices[0].delta.content');
    console.log('  5. 逐字追加到 LVGL 界面 → 局部刷新');
    process.exit(0);
  })
  .catch((err) => {
    console.error('');
    console.error('❌ 测试失败:', err.message);
    console.error('');
    console.error('💡 可能的问题：');
    console.error('  1. 检查 CONFIG.host 是否正确');
    console.error('  2. 是否需要添加 Authorization header？');
    console.error('  3. 网络连接是否正常？');
    process.exit(1);
  });
