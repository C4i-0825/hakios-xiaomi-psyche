/* Native on-device local IPA installer for HakiOS (zero certificate, zero PC, built-in file scanner). */
#import <UIKit/UIKit.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

@interface HakiInstallerVC : UIViewController <UITableViewDataSource, UITableViewDelegate, NSURLSessionDownloadDelegate>
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) UIButton *scanButton;
@property (nonatomic, strong) UIButton *urlButton;
@property (nonatomic, strong) UIButton *pathButton;
@property (nonatomic, strong) UITableView *tableView;
@property (nonatomic, strong) UIActivityIndicatorView *spinner;
@property (nonatomic, strong) NSMutableArray<NSString *> *ipaPaths;
- (void)installIPAFromPath:(NSString *)path;
@end

static void
scan_dir_for_ipa(const char *dirPath, int depth, NSMutableArray<NSString *> *results)
{
	if (depth <= 0 || results.count >= 200) return;
	DIR *d = opendir(dirPath);
	if (!d) return;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (ent->d_name[0] == '.') continue;
		char child[1024];
		int n = snprintf(child, sizeof(child), "%s/%s", dirPath, ent->d_name);
		if (n <= 0 || (size_t)n >= sizeof(child)) continue;
		struct stat st;
		if (lstat(child, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			if (strcmp(ent->d_name, "Caches") == 0 || strcmp(ent->d_name, "Library") == 0 && depth < 3) continue;
			scan_dir_for_ipa(child, depth - 1, results);
		} else if (S_ISREG(st.st_mode)) {
			size_t len = strlen(ent->d_name);
			if (len > 4 && strcasecmp(ent->d_name + len - 4, ".ipa") == 0) {
				[results addObject:[NSString stringWithUTF8String:child]];
			}
		}
	}
	closedir(d);
}

@implementation HakiInstallerVC

- (void)viewDidLoad {
	[super viewDidLoad];
	self.view.backgroundColor = [UIColor systemBackgroundColor];
	self.ipaPaths = [NSMutableArray array];

	UILabel *title = [[UILabel alloc] init];
	title.text = @"IPA 安装器";
	title.font = [UIFont boldSystemFontOfSize:26];
	title.textAlignment = NSTextAlignmentCenter;
	title.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:title];

	UILabel *sub = [[UILabel alloc] init];
	sub.text = @"HakiOS 本地免签名直装 · 自动持久化";
	sub.font = [UIFont systemFontOfSize:13];
	sub.textColor = [UIColor secondaryLabelColor];
	sub.textAlignment = NSTextAlignmentCenter;
	sub.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:sub];

	self.scanButton = [UIButton buttonWithType:UIButtonTypeSystem];
	[self.scanButton setTitle:@"刷新扫描" forState:UIControlStateNormal];
	self.scanButton.titleLabel.font = [UIFont boldSystemFontOfSize:14];
	self.scanButton.backgroundColor = [UIColor systemBlueColor];
	[self.scanButton setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
	self.scanButton.layer.cornerRadius = 10;
	self.scanButton.translatesAutoresizingMaskIntoConstraints = NO;
	[self.scanButton addTarget:self action:@selector(rescanTapped) forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:self.scanButton];

	self.urlButton = [UIButton buttonWithType:UIButtonTypeSystem];
	[self.urlButton setTitle:@"网址直装" forState:UIControlStateNormal];
	self.urlButton.titleLabel.font = [UIFont boldSystemFontOfSize:14];
	self.urlButton.backgroundColor = [UIColor systemGreenColor];
	[self.urlButton setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
	self.urlButton.layer.cornerRadius = 10;
	self.urlButton.translatesAutoresizingMaskIntoConstraints = NO;
	[self.urlButton addTarget:self action:@selector(urlDownloadTapped) forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:self.urlButton];

	self.pathButton = [UIButton buttonWithType:UIButtonTypeSystem];
	[self.pathButton setTitle:@"输入路径" forState:UIControlStateNormal];
	self.pathButton.titleLabel.font = [UIFont boldSystemFontOfSize:14];
	self.pathButton.backgroundColor = [UIColor secondarySystemFillColor];
	[self.pathButton setTitleColor:[UIColor labelColor] forState:UIControlStateNormal];
	self.pathButton.layer.cornerRadius = 10;
	self.pathButton.translatesAutoresizingMaskIntoConstraints = NO;
	[self.pathButton addTarget:self action:@selector(manualPathTapped) forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:self.pathButton];

	self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
	self.spinner.hidesWhenStopped = YES;
	self.spinner.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:self.spinner];

	self.statusLabel = [[UILabel alloc] init];
	self.statusLabel.text = @"正在扫描本机下载的 .ipa 文件...";
	self.statusLabel.font = [UIFont systemFontOfSize:13];
	self.statusLabel.textColor = [UIColor secondaryLabelColor];
	self.statusLabel.textAlignment = NSTextAlignmentCenter;
	self.statusLabel.numberOfLines = 0;
	self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:self.statusLabel];

	self.tableView = [[UITableView alloc] initWithFrame:CGRectMake(0, 0, 0, 0) style:UITableViewStyleInsetGrouped];
	self.tableView.dataSource = self;
	self.tableView.delegate = self;
	self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:self.tableView];

	[NSLayoutConstraint activateConstraints:@[
		[title.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[title.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:16],
		[sub.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[sub.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:4],
		[self.scanButton.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:16],
		[self.scanButton.topAnchor constraintEqualToAnchor:sub.bottomAnchor constant:14],
		[self.scanButton.heightAnchor constraintEqualToConstant:44],
		[self.urlButton.leadingAnchor constraintEqualToAnchor:self.scanButton.trailingAnchor constant:8],
		[self.urlButton.topAnchor constraintEqualToAnchor:self.scanButton.topAnchor],
		[self.urlButton.widthAnchor constraintEqualToAnchor:self.scanButton.widthAnchor],
		[self.urlButton.heightAnchor constraintEqualToConstant:44],
		[self.pathButton.leadingAnchor constraintEqualToAnchor:self.urlButton.trailingAnchor constant:8],
		[self.pathButton.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-16],
		[self.pathButton.topAnchor constraintEqualToAnchor:self.scanButton.topAnchor],
		[self.pathButton.widthAnchor constraintEqualToAnchor:self.scanButton.widthAnchor],
		[self.pathButton.heightAnchor constraintEqualToConstant:44],
		[self.spinner.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[self.spinner.topAnchor constraintEqualToAnchor:self.scanButton.bottomAnchor constant:8],
		[self.statusLabel.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:16],
		[self.statusLabel.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-16],
		[self.statusLabel.topAnchor constraintEqualToAnchor:self.spinner.bottomAnchor constant:4],
		[self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
		[self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
		[self.tableView.topAnchor constraintEqualToAnchor:self.statusLabel.bottomAnchor constant:8],
		[self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
	]];

	[self rescanTapped];
}

- (void)rescanTapped {
	self.scanButton.enabled = NO;
	[self.spinner startAnimating];
	self.statusLabel.textColor = [UIColor secondaryLabelColor];
	self.statusLabel.text = @"正在扫描本机 .ipa 文件...";
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		NSMutableArray<NSString *> *found = [NSMutableArray array];
		const char *roots[] = {
			"/private/var/mobile/Downloads",
			"/private/var/mobile/Documents",
			"/private/var/mobile/Media/Downloads",
			"/private/var/mobile/Containers/Shared/AppGroup",
			"/private/var/mobile/Containers/Data/Application",
			"/private/var/tmp",
			NULL
		};
		for (int i = 0; roots[i]; i++) {
			scan_dir_for_ipa(roots[i], 5, found);
		}
		dispatch_async(dispatch_get_main_queue(), ^{
			[self.spinner stopAnimating];
			self.scanButton.enabled = YES;
			self.ipaPaths = found;
			[self.tableView reloadData];
			if (found.count == 0) {
				self.statusLabel.text = @"未扫描到 .ipa 文件。\n请先用 Safari / iPA商店 下载 .ipa，再点「刷新扫描」或「共享 → IPA安装器」。";
			} else {
				self.statusLabel.text = [NSString stringWithFormat:@"找到 %lu 个本地 .ipa，点击任意一项即可直接安装：", (unsigned long)found.count];
			}
		});
	});
}

- (void)urlDownloadTapped {
	UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"从网址下载并安装 IPA"
		message:@"输入 http:// 或 https:// 的 .ipa 直链（支持局域网高速下载）" preferredStyle:UIAlertControllerStyleAlert];
	[alert addTextFieldWithConfigurationHandler:^(UITextField *tf) {
		tf.placeholder = @"http://192.168.10.58:8088/bilibili.ipa";
		tf.keyboardType = UIKeyboardTypeURL;
	}];
	[alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
	[alert addAction:[UIAlertAction actionWithTitle:@"下载安装" style:UIAlertActionStyleDefault handler:^(UIAlertAction *a) {
		NSString *text = [alert.textFields.firstObject.text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
		NSURL *u = [NSURL URLWithString:text];
		if (!u) return;
		self.scanButton.enabled = NO;
		self.urlButton.enabled = NO;
		[self.spinner startAnimating];
		self.statusLabel.textColor = [UIColor labelColor];
		self.statusLabel.text = [NSString stringWithFormat:@"正在连接下载：%@", text];
		NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration defaultSessionConfiguration];
		NSURLSession *sess = [NSURLSession sessionWithConfiguration:cfg delegate:self delegateQueue:[NSOperationQueue mainQueue]];
		[[sess downloadTaskWithURL:u] resume];
	}]];
	[self presentViewController:alert animated:YES completion:nil];
}

- (void)URLSession:(NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task
    didWriteData:(int64_t)bytesWritten totalBytesWritten:(int64_t)total totalBytesExpectedToWrite:(int64_t)expected {
	if (expected > 0) {
		double pct = (double)total * 100.0 / (double)expected;
		self.statusLabel.text = [NSString stringWithFormat:@"正在高速下载：%.1f / %.1f MB (%.0f%%)",
		    (double)total / 1048576.0, (double)expected / 1048576.0, pct];
	} else {
		self.statusLabel.text = [NSString stringWithFormat:@"正在高速下载：%.1f MB", (double)total / 1048576.0];
	}
}

- (void)URLSession:(NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task
    didFinishDownloadingToURL:(NSURL *)location {
	NSString *dst = @"/private/var/tmp/haki-dl.ipa";
	NSFileManager *fm = [NSFileManager defaultManager];
	[fm removeItemAtPath:dst error:nil];
	NSError *err = nil;
	BOOL ok = [fm moveItemAtURL:location toURL:[NSURL fileURLWithPath:dst] error:&err];
	[session finishTasksAndInvalidate];
	if (!ok) {
		[self.spinner stopAnimating];
		self.scanButton.enabled = YES;
		self.urlButton.enabled = YES;
		self.statusLabel.textColor = [UIColor systemRedColor];
		self.statusLabel.text = [NSString stringWithFormat:@"保存下载文件失败：%@", err.localizedDescription];
		return;
	}
	chmod(dst.fileSystemRepresentation, 0644);
	self.urlButton.enabled = YES;
	[self installIPAFromPath:dst];
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task didCompleteWithError:(NSError *)error {
	if (error) {
		[session finishTasksAndInvalidate];
		[self.spinner stopAnimating];
		self.scanButton.enabled = YES;
		self.urlButton.enabled = YES;
		self.statusLabel.textColor = [UIColor systemRedColor];
		self.statusLabel.text = [NSString stringWithFormat:@"下载失败：%@", error.localizedDescription];
	}
}

- (void)manualPathTapped {
	UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"手动输入 IPA 路径"
		message:@"输入本机 .ipa 完整路径" preferredStyle:UIAlertControllerStyleAlert];
	[alert addTextFieldWithConfigurationHandler:^(UITextField *tf) {
		tf.placeholder = @"/var/mobile/Downloads/app.ipa";
	}];
	[alert addAction:[UIAlertAction actionWithTitle:@"取消" style:UIAlertActionStyleCancel handler:nil]];
	[alert addAction:[UIAlertAction actionWithTitle:@"安装" style:UIAlertActionStyleDefault handler:^(UIAlertAction *a) {
		NSString *p = alert.textFields.firstObject.text;
		if (p.length > 0) [self installIPAFromPath:p];
	}]];
	[self presentViewController:alert animated:YES completion:nil];
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
	return (NSInteger)self.ipaPaths.count;
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
	UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:@"ipa"];
	if (!cell) {
		cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:@"ipa"];
		cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
	}
	NSString *path = self.ipaPaths[(NSUInteger)indexPath.row];
	struct stat st;
	double mb = 0;
	if (stat(path.fileSystemRepresentation, &st) == 0) {
		mb = (double)st.st_size / (1024.0 * 1024.0);
	}
	cell.textLabel.text = path.lastPathComponent;
	cell.textLabel.font = [UIFont boldSystemFontOfSize:15];
	cell.detailTextLabel.text = [NSString stringWithFormat:@"%.1f MB · %@", mb, path.stringByDeletingLastPathComponent];
	cell.detailTextLabel.textColor = [UIColor secondaryLabelColor];
	return cell;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
	[tableView deselectRowAtIndexPath:indexPath animated:YES];
	NSString *path = self.ipaPaths[(NSUInteger)indexPath.row];
	[self installIPAFromPath:path];
}

- (void)installIPAFromPath:(NSString *)path {
	if (!path || path.length == 0) return;
	self.scanButton.enabled = NO;
	[self.spinner startAnimating];
	self.statusLabel.textColor = [UIColor labelColor];
	self.statusLabel.text = [NSString stringWithFormat:@"正在安装：%@\n解压、注册并持久化中，请稍候...", path.lastPathComponent];

	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		NSString *resultText = nil;
		BOOL ok = NO;
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0) {
			resultText = @"安装失败：无法创建本地连接";
		} else {
			struct sockaddr_in addr;
			memset(&addr, 0, sizeof(addr));
			addr.sin_family = AF_INET;
			addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			addr.sin_port = htons(62099);
			if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
				resultText = @"安装失败：本地安装服务未就绪（127.0.0.1:62099）";
			} else {
				NSString *line = [path stringByAppendingString:@"\n"];
				const char *cstr = line.UTF8String;
				(void)write(fd, cstr, strlen(cstr));
				char rbuf[512];
				ssize_t n = read(fd, rbuf, sizeof(rbuf) - 1);
				if (n > 0) {
					rbuf[n] = '\0';
					NSString *resp = [[NSString stringWithUTF8String:rbuf] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
					if ([resp hasPrefix:@"OK:"]) {
						ok = YES;
						resultText = [NSString stringWithFormat:@"安装成功：%@\n已自动写入持久化存储，返回桌面即可打开！", [resp substringFromIndex:3]];
					} else {
						resultText = [NSString stringWithFormat:@"安装失败：%@", resp];
					}
				} else {
					resultText = @"安装失败：安装服务无响应";
				}
			}
			close(fd);
		}

		dispatch_async(dispatch_get_main_queue(), ^{
			[self.spinner stopAnimating];
			self.scanButton.enabled = YES;
			self.statusLabel.textColor = ok ? [UIColor systemGreenColor] : [UIColor systemRedColor];
			self.statusLabel.text = resultText;
		});
	});
}

@end

@interface HakiInstallerDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@property (nonatomic, strong) HakiInstallerVC *vc;
@end

@implementation HakiInstallerDelegate

- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
	self.window = [[UIWindow alloc] initWithFrame:[UIScreen mainScreen].bounds];
	self.vc = [[HakiInstallerVC alloc] init];
	self.window.rootViewController = self.vc;
	[self.window makeKeyAndVisible];
	return YES;
}

- (BOOL)application:(UIApplication *)app openURL:(NSURL *)url options:(NSDictionary<UIApplicationOpenURLOptionsKey,id> *)options {
	if (url.isFileURL) {
		[self.vc installIPAFromPath:url.path];
		return YES;
	}
	return NO;
}

@end

int main(int argc, char *argv[]) {
	@autoreleasepool {
		return UIApplicationMain(argc, argv, nil, NSStringFromClass([HakiInstallerDelegate class]));
	}
}
