import { useMemo, useState } from "react"
import { DeviceMetric, useDeviceValue } from "@viewkiln/device"

function MemoryRow({ title, source }: { title: string; source: string }) {
  return (
    <div className="w-[720px] h-[76px] flex flex-row items-center">
      <span className="w-[444px] text-[23px] font-medium text-[#202724]">{title}</span>
      <DeviceMetric property={source} className="w-[208px] h-[62px] text-[40px] font-medium text-right text-[#10201c]" />
      <span className="w-[68px] text-right text-[20px] text-[#586760]">KiB</span>
    </div>
  )
}

export default function Monitor() {
  const [largest, setLargest] = useState(false)
  const uptime = useDeviceValue("system.uptime", 0)
  const internal = useDeviceValue("memory.internal.free", 0)
  const external = useDeviceValue("memory.external.free", 0)
  const total = internal + external
  const usage = useDeviceValue("memory.external.used_percent", -1)
  const ready = usage >= 0
  const hot = usage >= 85
  const filled = useMemo(() => Math.min(100, Math.max(0, usage)) * 4, [usage])
  return (
    <main className="w-screen h-screen bg-[#f7f8f5] flex flex-col px-[40px]">
      <div className="flex flex-row items-center h-[54px]">
        <span className="w-[394px] text-[29px] font-bold text-[#142620]">系统监视器</span>
        <span className="w-[326px] text-[20px] text-right text-[#54625e]">ESP32-S3 · 可用 {total} KiB</span>
      </div>
      <div className="flex flex-row w-[720px] h-[36px] items-center">
        <span className="w-[158px] text-[18px] font-medium text-[#243832]">{hot ? "PSRAM 紧张" : "PSRAM 占用"}</span>
        <div className="w-[400px] h-[8px] bg-[#dce4df]">
          <div style={{ width: ready ? filled : 0 }} className={hot ? "h-[8px] bg-[#bd462c]" : "h-[8px] bg-[#006852]"} />
        </div>
        <DeviceMetric property="memory.external.used_percent" className="w-[134px] text-right text-[22px] font-medium text-[#142620]" />
        <span className="w-[28px] text-right text-[18px] text-[#54625e]">%</span>
      </div>
      <div className="w-[720px] h-[1px] bg-[#ced6d0]" />
      <div className="flex flex-row h-[150px] items-center">
        <div className="w-[514px] flex flex-col">
          <span className="text-[19px] text-[#54625e]">运行时间（秒）</span>
          <span className="w-[496px] h-[90px] text-[70px] font-medium text-[#006852]">{uptime}</span>
        </div>
        <div className="w-[206px] flex flex-col">
          <span className="w-[206px] text-right text-[19px] text-[#54625e]">任务数</span>
          <DeviceMetric property="system.tasks" className="w-[206px] h-[90px] text-right text-[58px] font-medium text-[#142620]" />
        </div>
      </div>
      <div className="flex flex-row w-[720px] h-[68px] items-center">
        <span className="w-[538px] text-[21px] font-medium text-[#54625e]">{largest ? "最大连续空闲块" : "可用内存"}</span>
        <button className="w-[182px] h-[56px] rounded-[10px] bg-[#dcece5] active:bg-[#a6d4c3] disabled:bg-[#e7eae7] disabled:text-[#687570] text-[19px] font-medium text-[#005844]"
          disabled={!ready} onClick={() => setLargest(!largest)}>{largest ? "查看可用内存" : "查看最大块"}</button>
      </div>
      {!largest && <div className="flex flex-col w-[720px] h-[152px]">
        <MemoryRow title="片内 RAM" source="memory.internal.free" />
        <MemoryRow title="PSRAM" source="memory.external.free" />
      </div>}
      {largest && <div className="flex flex-col w-[720px] h-[152px]">
        <MemoryRow title="片内 RAM" source="memory.internal.largest" />
        <MemoryRow title="PSRAM" source="memory.external.largest" />
      </div>}
    </main>
  )
}
