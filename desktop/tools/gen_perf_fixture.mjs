// 022 T024：性能探针夹具（cui_shot --perf）。用法：node gen_perf_fixture.mjs <输出.json> [会话数=2000] [消息数=10000] [图片数=3000]
// 第 0 个会话 u-big 带 <消息数> 条历史（初始只显示最近 30 条，page 等于消息数：一次向前翻页取完），其余为普通私聊。
import { writeFileSync } from 'node:fs';
const [out, nChats = '2000', nMsgs = '10000', nImgs = '3000'] = process.argv.slice(2);
if (!out) { console.error('用法：gen_perf_fixture.mjs <输出.json> [会话数] [消息数] [图片数]'); process.exit(2); }
const chats = [];
const N = +nChats;
for (let i = 0; i < N; i++) {
  const id = i === 0 ? 'u-big' : `u-p${i}`;
  const mm = String(i % 60).padStart(2, '0');
  const chat = {
    room_id: id, room_type: 'private', friend_user_id: `${id}-id`, friend_nickname: `Contacto ${i} Gómez`, unread_count: i % 7 === 0 ? 3 : 0,
    last_message: { id: `${id}-l`, content: `Último mensaje número ${i}, un texto algo más largo para elipsis`, message_type: 'text', created_at: `2026-11-20T10:${mm}:00Z`, sender_id: `${id}-id` },
  };
  if (i % 11 === 0) chat.is_pinned = i < 50;
  const e = { chat, ui: { av: 1 + (i % 7), ...(i === 0 ? { window: 30 } : {}) } };
  if (i === 0) e.history = { count: +nMsgs, from: '2026-01-01T00:00:00Z', step_min: 30, peer: `${id}-id` };
  e.messages = [{ message: { id: `${id}-l`, room_id: id, sender_id: `${id}-id`, content: chat.last_message.content, message_type: 'text', created_at: chat.last_message.created_at } }];
  chats.push(e);
}
const doc = {
  format: 1, about: 'T024 性能夹具（gen_perf_fixture.mjs 生成，不入库）', self: { id: 'me', name: 'Chen' }, open: 'u-big', clock: '15:00', auto_dates: true,
  today: '2026-11-20T15:00:00Z', page: +nMsgs, older_delay: 0.05, send: { sent_after: 0.6, read_after: 1.2 }, auto_reply: { delay: 999, replies: [] },
  shared: { media_av: Array.from({ length: +nImgs }, (_, i) => 1 + (i % 7)), files: [] }, chats,
};
writeFileSync(out, JSON.stringify(doc));
console.log(`${out}：${N} 个会话，u-big ${nMsgs} 条历史，${nImgs} 张共享图片`);
