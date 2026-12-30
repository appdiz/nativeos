#![no_std]
macro_rules! native_version {
    () => { concat!(env!("CARGO_PKG_VERSION_MINOR"), ".", env!("CARGO_PKG_VERSION_PATCH")) };
}
mod boot;
mod files;
mod offload;
mod store;
mod web;
use offload::offload;
mod telemetry;
use telemetry::Reading;
mod wifi;
mod enroll;

// Fixed-domain address notice. The watcher still verifies the SSH host key.
#[no_mangle]
pub extern "C" fn lab_wifi_notice(seed: &[u8; 32], ip: u32, packet: &mut [u8; 76]) {
    use zssh::ed25519_dalek::Signer;
    packet[..8].copy_from_slice(b"LabWifi1");
    packet[8..12].copy_from_slice(&ip.to_be_bytes());
    let signature = SigningKey::from_bytes(seed).sign(&packet[..12]);
    packet[12..].copy_from_slice(&signature.to_bytes());
}

// The paired USB loader pins the workstation signing key in the measured menu.
#[no_mangle]
pub unsafe extern "C" fn lab_verify_image(key: &[u8; 32], sig: &[u8; 64], data: *const u8, size: usize) -> i32 {
    use zssh::ed25519_dalek::Signature;
    let Ok(key) = VerifyingKey::from_bytes(key) else { return 0 };
    let image = unsafe { core::slice::from_raw_parts(data, size) };
    key.verify_strict(image, &Signature::from_bytes(sig)).is_ok() as i32
}

// Reuse the SHA-256 implementation already linked by SSH. The caller
// supplies a complete, readable buffer for the duration of this call.
/// Hash before the timer engine and device dispatcher start.
///
/// # Safety
/// Caller provides an immutable EFI image and a separate 32-byte output buffer.
#[no_mangle]
pub unsafe extern "C" fn boot_image_sha256(data: *const u8, size: usize, out: *mut [u8; 32]) {
    use sha2::{Digest, Sha256};
    let image = unsafe { core::slice::from_raw_parts(data, size) };
    unsafe { *out = Sha256::digest(image).into() };
}

// The driver retains the private, immutable image until this call returns.
// Yield between groups of four SHA-256 blocks, even on CPUs without SHA-NI.
#[no_mangle]
pub unsafe extern "C" fn firmware_sha256(data: *const u8, size: usize, expected: *const u8) -> i32 {
    use sha2::{Digest, Sha256};
    let mut image = unsafe { core::slice::from_raw_parts(data, size) };
    let digest = unsafe { core::slice::from_raw_parts(expected, 32) };
    let mut hash = Sha256::new();
    while image.len() > 256 {
        hash.update(&image[..256]);
        image = &image[256..];
        unsafe { device_turn() };
    }
    hash.update(image);
    (hash.finalize().as_slice() == digest) as i32
}

// The C poller retains ownership of Ethernet,
// link changes, DHCP, ARP and ICMP. SSH authenticates the client key.
use core::{
    cell::RefCell,
    fmt::{self, Write as _},
    future::{poll_fn, Future},
    task::{Context, Poll, Waker},
};
use embedded_io_async::{ErrorKind, ErrorType, Read, Write};
use rand_chacha::ChaCha20Rng;
use rand_core::{Rng, SeedableRng};
use smoltcp::{
    iface::{Config, Interface, SocketHandle, SocketSet, SocketStorage},
    phy::{self, Device, Medium},
    socket::tcp,
    time::{Duration, Instant},
    wire::{HardwareAddress, IpCidr, Ipv4Address},
};
use zssh::{
    ed25519_dalek::{SigningKey, VerifyingKey},
    AuthMethod, Behavior, PublicKey, Request, SecretKey, Transport, TransportError,
};

unsafe extern "C" {
    fn device_turn();
    fn lab_time() -> u64;
    // -1 means the lease or link ended. Each poll consumes at most one packet.
    fn lab_wait(tcp_us: u64);
    fn lab_wifi_select(name:*const u8,size:usize)->i32;
    fn lab_board_command(s: *const u8, n: usize, local: i32) -> u32;
    fn lab_board_cancel(code: u32);
    fn lab_board(code: u32, dst: *mut u8, cap: u32) -> i32;
    fn lab_listen();
    fn lab_service(resume: i32) -> i32;
    fn lab_transport(step: Option<unsafe extern "C" fn(*mut ()) -> u64>, arg: *mut ());
    fn lab_read(dst: *mut *const u8) -> i32;
    fn lab_release();
    fn lab_tx() -> *mut u8;
    fn lab_send(n: usize);
    fn lab_display(event: u32);
    fn lab_poweroff();
    fn lab_reboot();
    fn lab_live(next:*const u8)->i32;
    fn lab_dell(commit:i32,id:*const u8)->i32;
    fn lab_can_reboot() -> i32;
    fn lab_fault() -> !;
}
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    unsafe { lab_fault() }
}
fn now() -> Instant {
    Instant::from_millis(unsafe { lab_time() } as i64)
}
fn display(n: u32) {
    unsafe { lab_display(n) }
}
struct Link<'a>(Option<&'a [u8]>);
struct Rx<'a>(&'a [u8]);
struct Tx<'a>(&'a mut [u8]);
impl Link<'_> {
    fn tx(&mut self) -> Option<Tx<'_>> {
        // Only this foreground Device can reserve a free TX slot. The
        // exclusive borrow keeps it unique until consume or token drop.
        let p = unsafe { lab_tx() };
        if p.is_null() {
            return None;
        }
        Some(Tx(unsafe { core::slice::from_raw_parts_mut(p, 1500) }))
    }
}
impl phy::RxToken for Rx<'_> {
    fn consume<R, F: FnOnce(&[u8]) -> R>(self, f: F) -> R {
        f(self.0)
    }
}
impl phy::TxToken for Tx<'_> {
    fn consume<R, F: FnOnce(&mut [u8]) -> R>(self, n: usize, f: F) -> R {
        let data = &mut self.0[..n];
        data.fill(0);
        let r = f(data);
        // The device owns the buffer after this call. No further accesses.
        unsafe { lab_send(n) }
        r
    }
}
impl<'b> Device for Link<'b> {
    type RxToken<'a>
        = Rx<'a>
    where
        Self: 'a;
    type TxToken<'a>
        = Tx<'a>
    where
        Self: 'a;
    fn receive(&mut self, _: Instant) -> Option<(Rx<'_>, Tx<'_>)> {
        let packet = self.0.take()?;
        Some((Rx(packet), self.tx()?))
    }
    fn transmit(&mut self, _: Instant) -> Option<Tx<'_>> {
        self.tx()
    }
    fn capabilities(&self) -> phy::DeviceCapabilities {
        let mut c = phy::DeviceCapabilities::default();
        c.medium = Medium::Ip;
        c.max_transmission_unit = 1500;
        c
    }
}

struct Stream<'a, 'b> {
    set: &'a RefCell<SocketSet<'b>>,
    handle: SocketHandle,
}
impl ErrorType for Stream<'_, '_> {
    type Error = ErrorKind;
}
// SSH and the catalogue use identical socket readiness and flow control.
// EOF is a clean end of a byte stream. TLS requires the full outstanding span.
type Transfer = Poll<Result<usize, ErrorKind>>;
fn receive(tcp: &mut tcp::Socket<'_>, b: &mut [u8]) -> Transfer {
    if b.is_empty() || !tcp.may_recv() {
        return Poll::Ready(Ok(0));
    }
    if !tcp.can_recv() {
        return Poll::Pending;
    }
    Poll::Ready(tcp.recv_slice(b).map_err(|_| ErrorKind::ConnectionAborted))
}
fn send(tcp: &mut tcp::Socket<'_>, b: &[u8]) -> Transfer {
    if !tcp.may_send() {
        return Poll::Ready(Err(ErrorKind::ConnectionAborted));
    }
    if !tcp.can_send() && !b.is_empty() {
        return Poll::Pending;
    }
    Poll::Ready(tcp.send_slice(b).map_err(|_| ErrorKind::ConnectionAborted))
}
impl Read for Stream<'_, '_> {
    async fn read(&mut self, b: &mut [u8]) -> Result<usize, ErrorKind> {
        poll_fn(|_| receive(self.set.borrow_mut().get_mut(self.handle), b)).await
    }
}
impl Write for Stream<'_, '_> {
    async fn write(&mut self, b: &[u8]) -> Result<usize, ErrorKind> {
        poll_fn(|_| send(self.set.borrow_mut().get_mut(self.handle), b)).await
    }
    async fn flush(&mut self) -> Result<(), ErrorKind> {
        Ok(())
    }
}

// Keep the deferred power action separate from the 512-byte command payload.
#[derive(Clone, Copy, PartialEq)]
enum Power { Off, Reboot }

#[derive(Clone, Copy, PartialEq)]
enum Command<'a> {
    Live([u8;16]),
    Dell(bool,[u8;16]),
    WifiJoin,
    SelectWifi(&'a [u8]),
    Board(u32),
    Store(u8, u8),
    Read(Reading),
    Freq(u32),
    Core(u8, u8),
    Identify,
    Clear,
    Help,
    Exit,
    NoReset,
    Power(Power),
    Boot(&'a str),
    Files(&'a str),
    Unknown,
}
fn parse(s: &str) -> Command<'_> {
    match s.trim() {
        t if t == "store" || t.starts_with("store ") => store::parse(&t[5..]),
        t if t.starts_with("dell ") && t.len()==38 && t.is_ascii() => {
            let mut id=[0u8;16];
            for (i,v) in id.iter_mut().enumerate(){
                let Ok(byte)=u8::from_str_radix(&t[6+i*2..8+i*2],16) else{return Command::Unknown};
                *v=byte;
            }
            match t.as_bytes()[5] {
                b'L'=>Command::Live(id),
                b'P'=>Command::Dell(false,id),
                b'C'=>Command::Dell(true,id),
                _=>Command::Unknown,
            }
        }
        "reboot" if unsafe { lab_can_reboot() } == 0 => Command::NoReset,
        "poweroff" => Command::Power(Power::Off),
        "reboot" => Command::Power(Power::Reboot),
        t if t == "boot" || t.starts_with("boot ") => Command::Boot(t),
        t if matches!(t.split(' ').next(), Some("ls" | "cat" | "write" | "save")) =>
            Command::Files(t),
        "cores" => Command::Core(4, 0),
        t if t == "core" || t.starts_with("core ") => telemetry::parse_core(t),
        "freq" => Command::Freq(0),
        "freq max" => Command::Freq(3100),
        t if t.starts_with("freq ") => {
            let raw = t[5..].trim();
            let n = raw.parse::<u32>().unwrap_or(0);
            let ok = raw.bytes().all(|c| c.is_ascii_digit())
                && (800..=3100).contains(&n)
                && n % 100 == 0;
            Command::Freq(if ok { n } else { u32::MAX })
        }
        "cpu" => Command::Read(Reading::Cpu),
        "limits" => Command::Read(Reading::Limits),
        "temp" => Command::Read(Reading::Temp),
        t if t.starts_with("wifi select ") && (13..=44).contains(&t.len()) => {
            Command::SelectWifi(&t.as_bytes()[12..])
        }
        "wifi join" => Command::WifiJoin,
        t if t.starts_with("eject ") || t.starts_with("check ") => {
            let (op, mount) = t.split_once(' ').unwrap();
            let index = match mount.as_bytes() {
                b"/usb" => 0,
                [b'/', b'u', b's', b'b', n @ b'2'..=b'8'] => u32::from(*n - b'1'),
                _ => return Command::Unknown,
            };
            let base = if op == "eject" { 12 } else { 20 };
            Command::Board(base + index)
        }
        "irq" | "clocks" => Command::Read(Reading::Irq),
        "jitter" => Command::Read(Reading::Jitter),
        "irq latency" => Command::Read(Reading::IrqLatency),
        "status" => Command::Read(Reading::Status),
        "net" => Command::Read(Reading::Net),
        "identify" => Command::Identify,
        "clear" => Command::Clear,
        "help" => Command::Help,
        "exit" | "quit" => Command::Exit,
        t => match unsafe { lab_board_command(t.as_ptr(), t.len(), 0) } {
            0 => Command::Unknown,
            code => Command::Board(code),
        },
    }
}
struct Session<'a, 'b> {
    stream: Stream<'a, 'b>,
    rng: ChaCha20Rng,
    host: SecretKey,
    client: VerifyingKey,
}
impl<'a, 'b> Behavior for Session<'a, 'b> {
    type Stream = Stream<'a, 'b>;
    fn stream(&mut self) -> &mut Self::Stream {
        &mut self.stream
    }
    type Random = ChaCha20Rng;
    fn random(&mut self) -> &mut Self::Random {
        &mut self.rng
    }
    fn host_secret_key(&self) -> &SecretKey {
        &self.host
    }
    type User = ();
    fn allow_user(&mut self, user: &str, method: &AuthMethod) -> Option<()> {
        match method {
            AuthMethod::PublicKey(PublicKey::Ed25519 { public_key })
                if user == "lab" && public_key == &self.client =>
            {
                Some(())
            }
            _ => None,
        }
    }
    fn allow_shell(&self) -> bool {
        true
    }
    // ZSSH owns an exec request until the channel opens. Keep only the
    // bounded input there. Parsed arguments borrow it for a single reply.
    type Command = ([u8; 512], usize);
    fn parse_command(&mut self, c: &str) -> Self::Command {
        let mut line = [0; 512];
        let bytes = c.trim().as_bytes();
        if bytes.len() > line.len() { return (line, 0); }
        line[..bytes.len()].copy_from_slice(bytes);
        (line, bytes.len())
    }
}

struct Reply {
    bytes: [u8; 8192],
    status: u32,
    len: usize,
}
impl Reply {
    fn append_report(&mut self, n: i32) {
        self.len = (self.len + n.unsigned_abs() as usize).min(self.bytes.len());
        self.status |= (n < 0) as u32;
    }
}
impl fmt::Write for Reply {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        let end = self.len + s.len();
        self.bytes
            .get_mut(self.len..end)
            .ok_or(fmt::Error)?
            .copy_from_slice(s.as_bytes());
        self.len = end;
        Ok(())
    }
}
// A batch parks for one turn. Keep the foreground runnable until it resumes.
async fn yield_turn(runnable: &core::cell::Cell<bool>) {
    poll_fn(|_| {
        if runnable.replace(!runnable.get()) { Poll::Ready(()) } else { Poll::Pending }
    }).await;
}

// Arm cleanup before the first submission. On cancellation the inner
// offload drains the pinned reply before this guard releases the audit
// or measurement, even on disconnect during its first batch.
async fn board_reply(code: u32, out: &mut Reply, runnable: &core::cell::Cell<bool>) {
    struct Pending(u32);
    impl Drop for Pending {
        fn drop(&mut self) {
            if self.0 != 0 {
                unsafe { lab_board_cancel(self.0) };
            }
        }
    }
    let batched = matches!(code, 20..=27 | 52);
    let mut pending = Pending(if batched {code} else {0});
    let n = loop {
        let n = unsafe { offload(|| lab_board(code, out.bytes.as_mut_ptr(), out.bytes.len() as u32)) }.await;
        if n != 0 || !batched {
            pending.0 = 0;
            break n;
        }
        yield_turn(runnable).await;
    };
    out.append_report(n);
}

async fn answer(cmd: Command<'_>, runnable: &core::cell::Cell<bool>, out: &mut Reply) {
    let _=match cmd{
  Command::WifiJoin=>out.write_str("Use the encrypted provisioning channel.\r\n"),
  Command::SelectWifi(name)=>{
    if unsafe { offload(|| lab_wifi_select(name.as_ptr(),name.len())) }.await!=0 {out.write_str("Checking selected WPA2 network. Use wifi for status.\r\n")}
    else {out.status=1;out.write_str("Radio busy or unavailable.\r\n")}
  },
  Command::Live(id)=>{
    if unsafe {offload(|| lab_live(id.as_ptr()))}.await==1 {out.write_str("LiveQueued1\r\n")}
    else {out.status=1;out.write_str("LiveRejected1\r\n")}
  },
  Command::Dell(commit,id)=>{
    if unsafe {offload(|| lab_dell(commit as i32,id.as_ptr()))}.await==1 {out.write_str("DellAccepted1\r\n")}
    else {out.status=1;out.write_str("DellRejected1\r\n")}
  },
  Command::Board(code)=>{board_reply(code,out,runnable).await;Ok(())},
  Command::Store(index,op)=>{store::answer(index,op,out).await;Ok(())},
  Command::Core(..)|Command::Read(_)|Command::Freq(_)=>telemetry::answer(cmd,out).await,
  Command::Identify=>{display(2);out.write_str("Identification banner on the local display.\r\n")},
  Command::Clear=>{display(3);out.write_str("Identification banner cleared.\r\n")},
  Command::Help=>out.write_str("store    list | refresh | install/update/remove NAME   See store list for names\r\ngpu      Connected monitors and hardware scanout\r\ndesktop  Display state or display, files, computer, notepad, console, monitor, settings, sound, wifi, about, show\r\naudio    Devices and DMA status, audio test plays a short ping\r\nwifi     Radio status, wifi verify, wifi init, wifi scan (passive)\r\nboard    Hardware and drivers\r\ndriver check    Test bundled read-only PCI drivers\r\nio test  One second of paired read-only NVMe and USB checks\r\nsensors  CPU, PCH and power\r\nwatchdog Report watchdog state\r\nsata     AHCI link status\r\nusb      Hot-plug, devices and USB interrupts\r\ncheck /usb[N]    Read-only exFAT allocation check\r\neject /usb[N]    Flush and unmount a USB drive\r\npci      Devices or pci bars\r\nmem      Page pool or mem test\r\nsimd     Per-core vector checks and FIR timing\r\nmem copy       Warm RAM copy comparison\r\nmem latency    Dependent reads, 16 KiB to 32 MiB (cooperative batches)\r\nrtc      Boot clock plus elapsed time\r\nstatus   System and uptime\r\ncpu      Model, topology and frequency\r\ncores    Core jobs and load\r\ncore N   start [xorshift|fir], status, benchmark or stop (N = 1..3)\r\nfreq [MHz|max]    Active clock and target where supported\r\ntemp     Thermal sensors and headroom\r\nlimits   External PROCHOT, power and thermal limits\r\nirq      Local timers, Ethernet interrupts and idle time\r\nirq latency    Timer IRQ to foreground while awake, 100 ms\r\njitter   100 ms live timer lateness and SMI count\r\nboot     UEFI boot settings, read/write/verify\r\nnet      Ethernet counters\r\nnvme     NVMe boot device\r\ndma      NVMe queues | dma reads N (both), desktop N or remote N (0..3)\r\nfs       Workspace and read-only boot check\r\nls [dir] List files\r\ncat file Text preview\r\nwrite file text   Save or replace text (alias save)\r\nreboot   Restart the computer\r\npoweroff Shut down\r\nidentify Show a banner on the local display\r\nclear    Remove the banner\r\nexit     Close console\r\n"),
  Command::Boot(b)=>unsafe { offload(|| boot::answer(b,out)) }.await,
  Command::Files(b)=>{if !files::cli(b,out,runnable).await{out.status=1;}Ok(())},
  Command::NoReset=>{out.status=1;out.write_str("ACPI reset unavailable.\r\n")},
  Command::Power(Power::Off)=>out.write_str("Powering off.\r\n"),
  Command::Power(Power::Reboot)=>out.write_str("Restarting NativeOS.\r\n"),
  Command::Unknown=>out.write_str("Unknown command. Type help.\r\n"),
  Command::Exit=>out.write_str("Goodbye.\r\n")
 };
}

async fn serve<'a, 'b>(
    slot: &Slot,
    peer: &Slot,
    frame: &RefCell<files::Frame>,
    power: &core::cell::Cell<Option<Power>>,
    session: Session<'a, 'b>,
) -> Result<(), TransportError<Session<'a, 'b>>> {
    let mut packet = [0u8; 35000];
    let mut server = Transport::new(&mut packet, session);
    let mut channel = server.accept().await?;
    // Only an authenticated channel can claim the device and file APIs.
    // Keep this role until close, even if the other session disconnects.
    let observer = peer.role.get() == Role::Primary;
    slot.role.set(if observer { Role::Observer } else { Role::Primary });
    if peer.role.get() == Role::Idle {
        display(1);
    }
    let runnable = &slot.runnable;
    let (mut input, mut used, shell) = match channel.request() {
        Request::Sftp if observer => {
            channel.write_all_stderr(READ_ONLY).await?;
            return channel.exit(1).await;
        }
        Request::Sftp => {
            let Ok(mut packet) = frame.try_borrow_mut() else { return channel.exit(1).await };
            return files::run(channel, runnable, &mut packet).await;
        }
        Request::Exec((line, n)) => (line, n, false),
        Request::Shell => {
            if observer { channel.write_all_stdout(READ_ONLY).await?; }
            channel.write_all_stdout(concat!("NativeOS ", native_version!(), " | type help\r\n").as_bytes()).await?;
            ([0; 512], 0, true)
        }
    };
    loop {
        if shell {
            channel.write_all_stdout(b"lab> ").await?;
            used = 0;
            let mut overflow = false;
            // Return each byte of transport credit before writing a reply.
            let mut byte = [0; 1];
            loop {
                if channel.read_exact_stdin(&mut byte).await? == 0 { return channel.exit(0).await; }
                match byte[0] {
                    b'\n' | b'\r' if used == 0 && !overflow => continue,
                    b'\n' | b'\r' => break,
                    8 | 127 => used = used.saturating_sub(1),
                    b @ 32..=126 if used < input.len() => { input[used] = b; used += 1; }
                    _ => overflow = true,
                }
            }
            if overflow { used = 0; }
        }
        let cmd = parse(core::str::from_utf8(&input[..used]).unwrap_or(""));
        if observer && !observable(cmd) {
            if shell { channel.write_all_stdout(READ_ONLY).await?; continue; }
            channel.write_all_stderr(READ_ONLY).await?;
            return channel.exit(1).await;
        }
        if !shell && cmd == Command::WifiJoin {
            // Provisioning uses binary stdin exclusively.
            let mut b = zeroize::Zeroizing::new([0u8;65]);
            let ok = channel.read_exact_stdin(&mut *b).await? == b.len()
                && unsafe { offload(|| wifi::join(&b)) }.await;
            drop(b);
            return channel.exit(if ok {0} else {1}).await;
        }
        if let (false, Command::Power(action)) = (shell, cmd) { power.set(Some(action)); }
        let mut reply = Reply { bytes: [0; 8192], status: 0, len: 0 };
        answer(cmd, runnable, &mut reply).await;
        if matches!(cmd,Command::Dell(false,_)) && reply.status==0 { power.set(Some(Power::Reboot)); }
        channel.write_all_stdout(&reply.bytes[..reply.len]).await?;
        if !shell {
            return channel.exit(if cmd == Command::Unknown { 127 } else { reply.status }).await;
        }
        if let Command::Power(action) = cmd { power.set(Some(action)); }
        if cmd == Command::Exit || power.get().is_some() { return channel.exit(0).await; }
    }
}

const READ_ONLY: &[u8] = b"Primary console busy. Read only: status, net, irq, help, exit.\r\n";
fn observable(cmd: Command<'_>) -> bool {
    matches!(cmd, Command::Read(Reading::Status | Reading::Net | Reading::Irq) | Command::Help | Command::Exit)
}

#[derive(Clone, Copy, Default, PartialEq)]
enum Role {
    #[default]
    Idle,
    Primary,
    Observer,
}
struct Slot {
    handle: SocketHandle,
    role: core::cell::Cell<Role>,
    runnable: core::cell::Cell<bool>,
}

unsafe extern "C" {
    fn lab_keep_path(ip: u32, port: u16);
    fn lab_async_busy() -> i32;
}
fn interface(address: Ipv4Address, prefix: u8, rng: &mut ChaCha20Rng) -> Interface {
    let mut config = Config::new(HardwareAddress::Ip);
    config.random_seed = rng.next_u64();
    let mut iface = Interface::new(config, &mut Link(None), now());
    iface.update_ip_addrs(|ips| {
        let _ = ips.push(IpCidr::new(address.into(), prefix));
    });
    iface
}

fn tcp_socket(buf: &mut [u8]) -> tcp::Socket<'_> {
    let (rx, tx) = buf.split_at_mut(16384);
    let mut socket = tcp::Socket::new(tcp::SocketBuffer::new(rx), tcp::SocketBuffer::new(tx));
    socket.set_nagle_enabled(false);
    socket.set_ack_delay(None);
    socket
}

impl Slot {
    fn add<'a>(sockets: &mut SocketSet<'a>, buf: &'a mut [u8; 32768]) -> Self {
        let mut socket = tcp_socket(buf);
        socket.set_timeout(Some(Duration::from_secs(300)));
        Self {
            handle: sockets.add(socket),
            role: Default::default(),
            runnable: Default::default(),
        }
    }

    fn release(&self, peer: &Slot) {
        if self.role.replace(Role::Idle) != Role::Idle && peer.role.get() == Role::Idle {
            display(0);
        }
    }

    async fn listen(
        &self,
        peer: &Slot,
        set: &RefCell<SocketSet<'_>>,
        frame: &RefCell<files::Frame>,
        address: Ipv4Address,
        keys: &[u8; 64],
        client: VerifyingKey,
        mut rng: ChaCha20Rng,
    ) {
        loop {
            // Reset only this socket. Its peer may still be sending, closing
            // or waiting for the final ACK of its handshake.
            {
                let mut sockets = set.borrow_mut();
                let other = sockets.get::<tcp::Socket>(peer.handle).remote_endpoint();
                let (ip, port) = other.map(|ep| {
                    let smoltcp::wire::IpAddress::Ipv4(ip) = ep.addr;
                    (u32::from(ip), ep.port)
                }).unwrap_or_default();
                unsafe { lab_keep_path(ip, port) };
                let tcp = sockets.get_mut::<tcp::Socket>(self.handle);
                tcp.abort();
                if tcp.listen((address, 2222)).is_err() {
                    return;
                }
            }
            let mut syn = None;
            let connected = poll_fn(|_| {
                let sockets = set.borrow();
                let tcp = sockets.get::<tcp::Socket>(self.handle);
                match tcp.state() {
                    tcp::State::Listen if syn.is_none() => Poll::Pending,
                    tcp::State::SynReceived => {
                        let first = syn.get_or_insert_with(now);
                        if now() - *first > Duration::from_secs(8) {
                            Poll::Ready(false)
                        } else {
                            Poll::Pending
                        }
                    }
                    state => Poll::Ready(state == tcp::State::Established),
                }
            }).await;
            if !connected {
                continue;
            }
            let power = core::cell::Cell::new(None);
            {
                let session = Session {
                    stream: Stream { set, handle: self.handle },
                    rng: ChaCha20Rng::from_rng(&mut rng),
                    host: SecretKey::Ed25519 {
                        secret_key: SigningKey::from_bytes(keys[..32].try_into().unwrap()),
                    },
                    client,
                };
                let mut fut = core::pin::pin!(serve(self, peer, frame, &power, session));
                let started = now();
                poll_fn(|ctx| {
                    let timeout = if self.role.get() == Role::Idle { 20 } else { 900 };
                    if !set.borrow().get::<tcp::Socket>(self.handle).is_open()
                        || now() - started > Duration::from_secs(timeout)
                    {
                        // Preserve captures until the in-flight call finishes.
                        // The peer stays runnable even during a slow flush.
                        if self.role.get() == Role::Primary && unsafe { lab_async_busy() } != 0 {
                            return Poll::Pending;
                        }
                        Poll::Ready(())
                    } else {
                        fut.as_mut().poll(ctx).map(|_| ())
                    }
                }).await;
            }
            // Drop the pinned future and finish any device cleanup before
            // relinquishing ownership. TCP close itself never holds the slot.
            self.runnable.set(false);
            if self.role.get() == Role::Primary { files::release().await; }
            if power.get().is_none() {
                self.release(peer);
            }
            set.borrow_mut().get_mut::<tcp::Socket>(self.handle).close();
            let end = now() + Duration::from_secs(2);
            poll_fn(|_| {
                if now() >= end || !set.borrow().get::<tcp::Socket>(self.handle).is_open() {
                    Poll::Ready(())
                } else {
                    Poll::Pending
                }
            }).await;
            match power.get() {
                Some(Power::Reboot) => unsafe { lab_reboot() },
                Some(Power::Off) => unsafe { lab_poweroff() },
                _ => continue,
            }
            // The C callbacks enqueue a request. A failed reset must not
            // leave the new listener marked as an authenticated primary.
            self.release(peer);
        }
    }
}

fn finish_turn(iface: &mut Interface, set: &RefCell<SocketSet<'_>>, mut runnable: bool) -> bool {
    // A borrowed poll may have consumed the only RX interrupt. Let SSH
    // inspect the resulting bytes, send credit or handshake before idling.
    let Some(delay) = transport(iface, set, &mut runnable) else { return false };
    if !runnable {
        unsafe { lab_wait(delay) };
    }
    true
}

// The boot CPU borrows this callback for one synchronous call. It never
// polls the SSH future recursively or retains a reference past that call.
struct Progress<'a, 'b> {
    iface: &'a mut Interface,
    set: &'a RefCell<SocketSet<'b>>,
    received: bool,
}
const TCP_IDLE_US: u64 = 200_000;
unsafe extern "C" fn progress(arg: *mut ()) -> u64 {
    let p = &mut *arg.cast::<Progress<'_, '_>>();
    if p.set.try_borrow_mut().is_err() {
        return TCP_IDLE_US;
    }
    transport(p.iface, p.set, &mut p.received).unwrap_or(TCP_IDLE_US)
}
fn with_transport<R>(iface: &mut Interface, set: &RefCell<SocketSet<'_>>, work: impl FnOnce() -> R) -> (R, bool) {
    let mut p = Progress { iface, set, received: false };
    unsafe { lab_transport(Some(progress), core::ptr::addr_of_mut!(p).cast()) };
    let result = work();
    unsafe { lab_transport(None, core::ptr::null_mut()) };
    (result, p.received)
}

// Run at most one RX turn. The caller owns idle and lease checks.
fn transport(iface: &mut Interface, set: &RefCell<SocketSet<'_>>, received: &mut bool) -> Option<u64> {
    let mut pkt = core::ptr::null();
    let n = unsafe { lab_read(&mut pkt) };
    if n < 0 {
        return None;
    }
    if n > 0 {
        // A positive result loans exactly one DMA slot. smoltcp can
        // inspect its IP bytes only inside poll, even if it skips receive.
        if n > 1500 || pkt.is_null() {
            unsafe { lab_release() };
            return None;
        }
        {
            let bytes = unsafe { core::slice::from_raw_parts(pkt, n as usize) };
            iface.poll(now(), &mut Link(Some(bytes)), &mut set.borrow_mut());
        }
        unsafe { lab_release() };
        *received = true;
        return Some(0);
    }
    let stamp = now();
    let mut sockets = set.borrow_mut();
    iface.poll(stamp, &mut Link(None), &mut sockets);
    Some(iface.poll_delay(stamp, &sockets)
        .map(|d| d.total_micros().min(1_000_000))
        .unwrap_or(TCP_IDLE_US))
}

#[no_mangle]
pub unsafe extern "C" fn console_run(ip: u32, keys: *const [u8; 64], seed: *const [u8; 32]) {
    if keys.is_null() {
        web::run(ip, ChaCha20Rng::from_seed(*seed));
        return;
    }
    run_ssh(ip, keys, seed);
}

// Keep the large SSH futures off the unprovisioned client stack.
#[inline(never)]
unsafe fn run_ssh(ip: u32, keys: *const [u8; 64], seed: *const [u8; 32]) {
    let k = &*keys;
    let Ok(client) = VerifyingKey::from_bytes(k[32..].try_into().unwrap()) else {
        return;
    };
    if client.is_weak() {
        return;
    }
    let mut rng = ChaCha20Rng::from_seed(*seed);
    let address = Ipv4Address::from(ip.to_be_bytes());
    let mut iface = interface(address, 24, &mut rng);
    let mut ctx = Context::from_waker(Waker::noop());
    let mut storage = [const { SocketStorage::EMPTY }; 4];
    let mut sockets = SocketSet::new(&mut storage[..]);
    let mut first_buf = [0; 32768];
    let mut second_buf = [0; 32768];
    let mut query = [None];
    let mut web_buf = [0u8; 20480];
    let mut web = web::Client::new(&mut sockets, &mut query, &mut web_buf);
    let a = Slot::add(&mut sockets, &mut first_buf);
    let b = Slot::add(&mut sockets, &mut second_buf);
    let set = RefCell::new(sockets);
    let frame = RefCell::new(files::Frame::new());
    let mut first = core::pin::pin!(a.listen(&b, &set, &frame, address, k, client, ChaCha20Rng::from_rng(&mut rng)));
    let mut second = core::pin::pin!(b.listen(&a, &set, &frame, address, k, client, ChaCha20Rng::from_rng(&mut rng)));
    display(0);
    unsafe { lab_listen() };
    let runnable = || a.runnable.get() || b.runnable.get();
    let mut closing = false;
    loop {
        let (resume, received) = with_transport(&mut iface, &set, || {
            // Power owns the devices. Only timers, device completions and
            // TCP may run until a refused flush returns them to the user.
            if closing {
                return Some(unsafe { lab_service(0) });
            }
            if first.as_mut().poll(&mut ctx).is_ready() || second.as_mut().poll(&mut ctx).is_ready() {
                return None;
            }
            let primary = if a.role.get() == Role::Primary {
                Some(first.as_mut())
            } else if b.role.get() == Role::Primary {
                Some(second.as_mut())
            } else {
                None
            };
            // A command timer belongs to the primary only. Resume it before
            // the next RX turn and never borrow another session's callback.
            let service = unsafe { lab_service((primary.is_some() && !runnable()) as i32) };
            if service == 1 {
                if let Some(mut owner) = primary {
                    if owner.as_mut().poll(&mut ctx).is_ready() {
                        return None;
                    }
                }
            }
            Some(service)
        });
        match resume {
            None => return,
            Some(-1) => continue,
            _ => (),
        }
        let paused = closing;
        closing = resume == Some(2);
        let send = !closing && web.turn(&mut iface, &set, &mut rng);
        if !finish_turn(&mut iface, &set, send || received || (!closing && (paused || runnable()))) {
            return;
        }
    }
}
