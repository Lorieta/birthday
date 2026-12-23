'use client';

import { useState, useEffect, useCallback } from 'react';

const ESP32_IP = 'http://10.81.248.175';

export default function WifiConfigPage() {
  const [networks, setNetworks] = useState<{ ssid: string; rssi: number }[]>([]);
  const [scanning, setScanning] = useState(false);
  const [ssid, setSsid] = useState('');
  const [pass, setPass] = useState('');
  const [currentSsid, setCurrentSsid] = useState<string | null>(null);
  const [status, setStatus] = useState<'idle' | 'scanning' | 'saving' | 'success' | 'error'>('idle');
  const [message, setMessage] = useState('');
  const [scanError, setScanError] = useState<string | null>(null);

  const scanNetworks = useCallback(async () => {
    setScanning(true);
    setScanError(null);
    try {
      const res = await fetch(`${ESP32_IP}/wifi-scan`, {
        headers: { Accept: 'application/json' },
        signal: AbortSignal.timeout(10_000),
      });
      if (!res.ok) throw new Error(`Scan failed: ${res.status}`);
      const data = await res.json();
      const list: { ssid: string; rssi: number }[] = data.networks ?? [];
      setNetworks(list);
    } catch (err: any) {
      setScanError(err?.message ?? 'Scan failed');
      setNetworks([]);
    } finally {
      setScanning(false);
    }
  }, []);

  useEffect(() => {
    scanNetworks();
  }, [scanNetworks]);

  const saveConfig = async (e: React.FormEvent) => {
    e.preventDefault();
    if (!ssid) {
      setStatus('error');
      setMessage('SSID is required.');
      return;
    }
    setStatus('saving');
    setMessage('');
    try {
      const res = await fetch(`${ESP32_IP}/wifi-config`, {
        method: 'POST',
        headers: {
          'Content-Type': 'application/json',
          Accept: 'application/json',
        },
        body: JSON.stringify({ ssid, pass }),
        signal: AbortSignal.timeout(10_000),
      });
      const data = await res.json();
      if (res.ok && data.ok) {
        setStatus('success');
        setMessage(data.message ?? 'Saved. The device will reboot and connect to the new network.');
      } else {
        setStatus('error');
        setMessage(data.error ?? `Save failed: ${res.status}`);
      }
    } catch (err: any) {
      setStatus('error');
      setMessage(err?.message ?? 'Could not reach the device.');
    }
  };

  const rssiBars = (rssi: number) => {
    if (rssi >= -50) return 5;
    if (rssi >= -60) return 4;
    if (rssi >= -70) return 3;
    if (rssi >= -80) return 2;
    return 1;
  };

  return (
    <div style={{ minHeight: '100vh', background: '#0f172a', color: '#e2e8f0', fontFamily: 'system-ui, sans-serif', padding: '16px' }}>
      <h1 style={{ marginTop: 0, fontSize: '20px', marginBottom: 16 }}>ESP32 WiFi Setup</h1>

      <div style={{ background: '#1e293b', borderRadius: 8, padding: 16, marginBottom: 16 }}>
        <p style={{ margin: 0, fontSize: '14px', opacity: 0.8 }}>Device IP:</p>
        <p style={{ margin: 0, fontSize: '18px', fontWeight: 600, color: '#22d3ee' }}>
          {ESP32_IP.replace('http://', '')}
        </p>
        {currentSsid && (
          <>
            <p style={{ margin: '8px 0 0 0', fontSize: '14px', opacity: 0.8 }}>Connected to:</p>
            <p style={{ margin: 0, fontSize: '16px', fontWeight: 500 }}>{currentSsid}</p>
          </>
        )}
      </div>

      <section style={{ marginBottom: 16 }}>
        <button
          onClick={scanNetworks}
          disabled={scanning}
          style={{
            width: '100%',
            padding: '12px',
            background: scanning ? '#64748b' : '#3b82f6',
            color: '#fff',
            border: 'none',
            borderRadius: 6,
            fontSize: '16px',
            fontWeight: 500,
            cursor: scanning ? 'not-allowed' : 'pointer',
          }}
        >
          {scanning ? 'Scanning…' : 'Scan for Networks'}
        </button>
        {scanError && (
          <p style={{ margin: '8px 0 0 0', color: '#ef4444', fontSize: '14px' }}>
            {scanError}
          </p>
        )}
      </section>

      <section style={{ marginBottom: 16 }}>
        <p style={{ margin: '0 0 8px 0', fontSize: '14px', opacity: 0.8 }}>Available Networks</p>
        {scanning && !networks.length ? (
          <p style={{ fontSize: '14px', opacity: 0.7 }}>Scanning…</p>
        ) : networks.length === 0 ? (
          <p style={{ fontSize: '14px', opacity: 0.7 }}>No networks found.</p>
        ) : (
          <div style={{ display: 'grid', gap: 6 }}>
            {networks
              .slice(0, 20)
              .map((net) => (
                <button
                  key={net.ssid}
                  onClick={() => {
                    setSsid(net.ssid);
                    setStatus('idle');
                    setMessage('');
                  }}
                  style={{
                    display: 'flex',
                    alignItems: 'center',
                    justifyContent: 'space-between',
                    padding: '10px 12px',
                    background: '#334155',
                    border: '1px solid #475569',
                    borderRadius: 6,
                    color: '#e2e8f0',
                    fontSize: '14px',
                    cursor: 'pointer',
                    textAlign: 'left',
                  }}
                >
                  <span style={{ fontWeight: 500 }}>{net.ssid}</span>
                  <span style={{ fontSize: '11px', opacity: 0.7 }}>
                    {net.rssi} dBm{' '}
                    {[1, 2, 3, 4, 5]
                      .map((i) => (i <= rssiBars(net.rssi) ? '▪' : '▫'))
                      .join('')}
                  </span>
                </button>
              ))}
          </div>
        )}
      </section>

      <form onSubmit={saveConfig} style={{ background: '#1e293b', borderRadius: 8, padding: 16 }}>
        <p style={{ margin: '0 0 8px 0', fontSize: '14px', opacity: 0.8 }}>Change WiFi</p>

        <div style={{ marginBottom: 12 }}>
          <label style={{ display: 'block', fontSize: '13px', opacity: 0.8, marginBottom: 4 }}>
            Network name (SSID)
          </label>
          <input
            value={ssid}
            onChange={(e) => setSsid(e.target.value)}
            placeholder="SSID"
            style={{
              width: '100%',
              padding: '10px',
              background: '#0f172a',
              border: '1px solid #475569',
              borderRadius: 6,
              color: '#e2e8f0',
              fontSize: '16px',
              boxSizing: 'border-box',
            }}
          />
        </div>

        <div style={{ marginBottom: 12 }}>
          <label style={{ display: 'block', fontSize: '13px', opacity: 0.8, marginBottom: 4 }}>
            Password
          </label>
          <input
            value={pass}
            onChange={(e) => setPass(e.target.value)}
            type="password"
            placeholder="Password"
            style={{
              width: '100%',
              padding: '10px',
              background: '#0f172a',
              border: '1px solid #475569',
              borderRadius: 6,
              color: '#e2e8f0',
              fontSize: '16px',
              boxSizing: 'border-box',
            }}
          />
        </div>

        <button
          type="submit"
          disabled={status === 'saving'}
          style={{
            width: '100%',
            padding: '12px',
            background: status === 'saving' ? '#64748b' : '#22c55e',
            color: '#fff',
            border: 'none',
            borderRadius: 6,
            fontSize: '16px',
            fontWeight: 600,
            cursor: status === 'saving' ? 'not-allowed' : 'pointer',
          }}
        >
          {status === 'saving' ? 'Saving…' : 'Save & Reboot Device'}
        </button>
      </form>

      {message && (
        <div
          style={{
            marginTop: 16,
            padding: 12,
            borderRadius: 6,
            background:
              status === 'success'
                ? '#166534'
                : status === 'error'
                  ? '#7f1d1d'
                  : '#1e3a5f',
            color: '#fff',
            fontSize: '14px',
          }}
        >
          {message}
        </div>
      )}
    </div>
  );
}
