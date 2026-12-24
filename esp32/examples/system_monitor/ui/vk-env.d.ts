// ViewKiln generated 8a712995
// Derived from the selected device catalog.
declare module "@viewkiln/device" { export function useDeviceValue(property: 'system.uptime', fallback: number): number; }
declare module "@viewkiln/device" { export function useDeviceValue(property: 'memory.internal.free', fallback: number): number; }
declare module "@viewkiln/device" { export function useDeviceValue(property: 'memory.external.free', fallback: number): number; }
declare module "@viewkiln/device" { export function useDeviceValue(property: 'system.tasks', fallback: number): number; }
declare module "@viewkiln/device" { export function useDeviceValue(property: 'memory.internal.largest', fallback: number): number; }
declare module "@viewkiln/device" { export function useDeviceValue(property: 'memory.external.largest', fallback: number): number; }
declare module "@viewkiln/device" { export function useDeviceValue(property: 'memory.external.used_percent', fallback: number): number; }
declare module "@viewkiln/device" {
  export function DeviceMetric(props: ({ property: 'system.uptime'; kind?: 'i32'; digits?: 0 } | { property: 'memory.internal.free'; kind?: 'i32'; digits?: 0 } | { property: 'memory.external.free'; kind?: 'i32'; digits?: 0 } | { property: 'system.tasks'; kind?: 'i32'; digits?: 0 } | { property: 'memory.internal.largest'; kind?: 'i32'; digits?: 0 } | { property: 'memory.external.largest'; kind?: 'i32'; digits?: 0 } | { property: 'memory.external.used_percent'; kind?: 'i32'; digits?: 0 }) & { fallback?: string | number; charset?: string; className?: string }): any;
}
// No capabilities exported by firmware.
