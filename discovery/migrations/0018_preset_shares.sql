-- 1.1.5: compartilhar um preset por QR/link sem mandar o projeto inteiro
-- (preset_share.js). O preset é JSON pequeno (o mesmo arquivo de "Meus presets")
-- e mora aqui mesmo; o link público é /p/<id> e o app busca /api/presets/share/<id>.
-- O mesmo preset da mesma conta devolve o mesmo id (UNIQUE uid+sha256): o QR não
-- muda a cada toque. Sai com a conta (contas.js apaga junto).
CREATE TABLE IF NOT EXISTS preset_shares (
  id TEXT PRIMARY KEY,
  uid TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  kind TEXT NOT NULL CHECK (kind IN ('effects', 'text', 'animation', 'caption', 'curve')),
  name TEXT NOT NULL DEFAULT '',
  payload TEXT NOT NULL,
  bytes INTEGER NOT NULL,
  sha256 TEXT NOT NULL,
  downloads INTEGER NOT NULL DEFAULT 0,
  created_at INTEGER NOT NULL,
  UNIQUE (uid, sha256)
);
CREATE INDEX IF NOT EXISTS preset_shares_owner ON preset_shares(uid, created_at);
