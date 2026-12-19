/* Native on-device local IPA installer for HakiOS (zero certificate, zero PC). */
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

@interface HakiInstallerVC : UIViewController <UIDocumentPickerDelegate>
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) UIButton *pickButton;
@property (nonatomic, strong) UIActivityIndicatorView *spinner;
- (void)installIPAFromURL:(NSURL *)url;
@end

@implementation HakiInstallerVC

- (void)viewDidLoad {
	[super viewDidLoad];
	self.view.backgroundColor = [UIColor systemBackgroundColor];

	UILabel *title = [[UILabel alloc] init];
	title.text = @"IPA 安装器";
	title.font = [UIFont boldSystemFontOfSize:30];
	title.textAlignment = NSTextAlignmentCenter;
	title.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:title];

	UILabel *sub = [[UILabel alloc] init];
	sub.text = @"HakiOS 本地免签名直装 · 自动持久化";
	sub.font = [UIFont systemFontOfSize:15];
	sub.textColor = [UIColor secondaryLabelColor];
	sub.textAlignment = NSTextAlignmentCenter;
	sub.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:sub];

	self.pickButton = [UIButton buttonWithType:UIButtonTypeSystem];
	[self.pickButton setTitle:@"选择本地 .ipa 文件安装" forState:UIControlStateNormal];
	self.pickButton.titleLabel.font = [UIFont boldSystemFontOfSize:18];
	self.pickButton.backgroundColor = [UIColor systemBlueColor];
	[self.pickButton setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
	self.pickButton.layer.cornerRadius = 14;
	self.pickButton.translatesAutoresizingMaskIntoConstraints = NO;
	[self.pickButton addTarget:self action:@selector(pickTapped) forControlEvents:UIControlEventTouchUpInside];
	[self.view addSubview:self.pickButton];

	self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleLarge];
	self.spinner.hidesWhenStopped = YES;
	self.spinner.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:self.spinner];

	self.statusLabel = [[UILabel alloc] init];
	self.statusLabel.text = @"支持从「文件」直接选择 .ipa，或在 Safari / iPA商店 中点击「共享 → IPA 安装器」。\n\n提示：仅支持已砸壳或开源 .ipa（cryptid = 0）。";
	self.statusLabel.font = [UIFont systemFontOfSize:14];
	self.statusLabel.textColor = [UIColor secondaryLabelColor];
	self.statusLabel.textAlignment = NSTextAlignmentCenter;
	self.statusLabel.numberOfLines = 0;
	self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:self.statusLabel];

	[NSLayoutConstraint activateConstraints:@[
		[title.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[title.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:70],
		[sub.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[sub.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:10],
		[self.pickButton.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[self.pickButton.topAnchor constraintEqualToAnchor:sub.bottomAnchor constant:48],
		[self.pickButton.widthAnchor constraintEqualToConstant:280],
		[self.pickButton.heightAnchor constraintEqualToConstant:54],
		[self.spinner.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
		[self.spinner.topAnchor constraintEqualToAnchor:self.pickButton.bottomAnchor constant:24],
		[self.statusLabel.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:28],
		[self.statusLabel.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-28],
		[self.statusLabel.topAnchor constraintEqualToAnchor:self.spinner.bottomAnchor constant:16],
	]];
}

- (void)pickTapped {
	UTType *ipaType = [UTType typeWithFilenameExtension:@"ipa"];
	NSArray<UTType *> *types = ipaType ? @[ipaType, UTTypeData, UTTypeItem] : @[UTTypeData, UTTypeItem];
	UIDocumentPickerViewController *picker = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types asCopy:YES];
	picker.delegate = self;
	picker.allowsMultipleSelection = NO;
	[self presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController *)controller didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
	if (urls.count > 0) {
		[self installIPAFromURL:urls.firstObject];
	}
}

- (void)installIPAFromURL:(NSURL *)url {
	if (!url) return;
	self.pickButton.enabled = NO;
	[self.spinner startAnimating];
	self.statusLabel.textColor = [UIColor labelColor];
	self.statusLabel.text = [NSString stringWithFormat:@"正在安装：%@\n解压、注册并持久化中，请稍候...", url.lastPathComponent];

	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		BOOL scoped = [url startAccessingSecurityScopedResource];
		NSString *tmpPath = @"/private/var/tmp/haki-local-install.ipa";
		NSFileManager *fm = [NSFileManager defaultManager];
		[fm removeItemAtPath:tmpPath error:nil];
		NSError *copyErr = nil;
		BOOL copied = [fm copyItemAtPath:url.path toPath:tmpPath error:&copyErr];
		if (scoped) [url stopAccessingSecurityScopedResource];

		NSString *sendPath = copied ? tmpPath : url.path;
		if (copied) chmod(tmpPath.fileSystemRepresentation, 0644);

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
				NSString *line = [sendPath stringByAppendingString:@"\n"];
				const char *cstr = line.UTF8String;
				(void)write(fd, cstr, strlen(cstr));
				char rbuf[512];
				ssize_t n = read(fd, rbuf, sizeof(rbuf) - 1);
				if (n > 0) {
					rbuf[n] = '\0';
					NSString *resp = [[NSString stringWithUTF8String:rbuf] stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
					if ([resp hasPrefix:@"OK:"]) {
						ok = YES;
						resultText = [NSString stringWithFormat:@"安装成功：%@\n已自动写入持久化存储，返回桌面即可看到图标！", [resp substringFromIndex:3]];
					} else {
						resultText = [NSString stringWithFormat:@"安装失败：%@", resp];
					}
				} else {
					resultText = @"安装失败：安装服务无响应";
				}
			}
			close(fd);
		}
		if (copied) [fm removeItemAtPath:tmpPath error:nil];

		dispatch_async(dispatch_get_main_queue(), ^{
			[self.spinner stopAnimating];
			self.pickButton.enabled = YES;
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
		[self.vc installIPAFromURL:url];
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
