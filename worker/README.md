# 小分身 · 主屏幕原生推送中转（Cloudflare Worker）

零依赖、纯 Web Crypto 实现标准 **RFC 8291 (`aes128gcm`) + RFC 8292 (VAPID)** Web Push，免费运行在 Cloudflare Workers（每天 10 万次免费额度）。

部署后，M5StickS3 发消息/语音/想你时：
**M5StickS3 → Cloudflare Worker → 苹果 APNs / Google FCM → iPhone 锁屏原生弹窗（小分身图标）→ 点通知直接打开主屏幕上的「小分身」App！**

---

## 方式一：命令行一键部署（推荐，约 2 分钟）

1. 生成专属 VAPID 密钥与推送密码：
   ```bash
   node worker/gen-keys.mjs
   ```
2. 登录 Cloudflare（会弹出浏览器授权一次）：
   ```bash
   cd worker
   npx wrangler login
   ```
3. 创建 KV 存储（用来保存订阅的手机）：
   ```bash
   npx wrangler kv namespace create SUBS
   ```
   把输出里的 `id = "..."` 取消注释填进 `worker/wrangler.toml` 的 `[[kv_namespaces]]`。
4. 写入第 1 步生成的 3 个密钥（按提示粘贴）：
   ```bash
   npx wrangler secret put VAPID_PUBLIC_KEY
   npx wrangler secret put VAPID_PRIVATE_JWK
   npx wrangler secret put PUSH_SECRET
   ```
5. 部署：
   ```bash
   npx wrangler deploy
   ```
6. 把部署得到的推送地址 `https://companion-webpush.<你的子域>.workers.dev/push/puppy01?secret=<PUSH_SECRET>` 贴进**主屏幕「小分身」→ 设备 → 主屏幕原生推送**，点「**开启本机推送并测试**」即可！

---

## 方式二：Cloudflare 网页后台粘贴部署（无需装 CLI）

1. 打开 [Cloudflare Dashboard](https://dash.cloudflare.com/) → 左侧 **Workers & Pages** → **KV** → 创建一个命名空间 `SUBS`。
2. 回到 **Workers & Pages** → **Create Worker**（取名 `companion-webpush`）→ 点 **Edit code**，把 `worker/src/index.js` 全文粘贴进去并 **Deploy**。
3. 在 Worker 的 **Settings → Bindings** 中绑定 KV：`Variable name = SUBS`，选择刚建的命名空间。
4. 在 **Settings → Variables and Secrets** 中添加 4 个变量（运行 `node worker/gen-keys.mjs` 获取前 3 个值）：
   - `VAPID_PUBLIC_KEY`（Plaintext 或 Secret）
   - `VAPID_PRIVATE_JWK`（Secret）
   - `PUSH_SECRET`（Secret）
   - `VAPID_SUBJECT` = `mailto:push@ziyanzjzj.github.io`
5. 把 `https://companion-webpush.<你的子域>.workers.dev/push/puppy01?secret=<PUSH_SECRET>` 贴进主屏幕「小分身」开启即可！
